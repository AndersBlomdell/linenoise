/* linenoise.c -- guerrilla line editing library against the idea that a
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
 *
 * References:
 * - http://invisible-island.net/xterm/ctlseqs/ctlseqs.html
 * - http://www.3waylabs.com/nw/WWW/products/wizcon/vt220.html
 *
 * Todo list:
 * - Filter bogus Ctrl+<char> combinations.
 * - Win32 support
 *
 * Bloat:
 * - History search like Ctrl+r in readline?
 *
 * List of escape sequences used by this program, we do everything just
 * with three sequences. In order to be so cheap we may have some
 * flickering effect with some slow terminal, but the lesser sequences
 * the more compatible.
 *
 * EL (Erase Line)
 *    Sequence: ESC [ n K
 *    Effect: if n is 0 or missing, clear from cursor to end of line
 *    Effect: if n is 1, clear from beginning of line to cursor
 *    Effect: if n is 2, clear entire line
 *
 * CUF (CUrsor Forward)
 *    Sequence: ESC [ n C
 *    Effect: moves cursor forward n chars
 *
 * CUB (CUrsor Backward)
 *    Sequence: ESC [ n D
 *    Effect: moves cursor backward n chars
 *
 * The following is used to get the terminal width if getting
 * the width with the TIOCGWINSZ ioctl fails
 *
 * DSR (Device Status Report)
 *    Sequence: ESC [ 6 n
 *    Effect: reports the current cusor position as ESC [ n ; m R
 *            where n is the row and m is the column
 *
 * When multi line mode is enabled, we also use an additional escape
 * sequence. However multi line editing is disabled by default.
 *
 * CUU (Cursor Up)
 *    Sequence: ESC [ n A
 *    Effect: moves cursor up of n chars.
 *
 * CUD (Cursor Down)
 *    Sequence: ESC [ n B
 *    Effect: moves cursor down of n chars.
 *
 * When linenoiseClearScreen() is called, two additional escape sequences
 * are used in order to clear the screen and position the cursor at home
 * position.
 *
 * CUP (Cursor position)
 *    Sequence: ESC [ H
 *    Effect: moves the cursor to upper left corner
 *
 * ED (Erase display)
 *    Sequence: ESC [ 2 J
 *    Effect: clear the whole screen
 *
 */

/* Debugging macro. */
#if 1
#define DEBUG(...) fprintf(__VA_ARGS__)
#else
#define DEBUG(...)
#endif

#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <stdint.h>
#include <assert.h>
#include "linenoise-core.h"
#include "linenoise-internal.h"
#include "linenoise-history.h"

#define LINENOISE_MAX_LINE (1024*1024)      // That will get dynamically allocated
#define LINENOISE_INITIAL_BUFLEN 4096
#define PASTE_FOLD_THRESHOLD 200            // Min bytes to fold a single-line paste.
#define PASTE_MAX_BYTES LINENOISE_MAX_LINE

/* =========================== UTF-8 support ================================ */

/* Decode a UTF-8 sequence starting at 's' into a Unicode codepoint.
 * Returns the codepoint value. Assumes valid UTF-8 encoding. */
static uint32_t utf8DecodeChar(const char *s, size_t *len) {
    unsigned char *p = (unsigned char *)s;
    uint32_t cp;

    if ((*p & 0x80) == 0) {
        *len = 1;
        return *p;
    } else if ((*p & 0xE0) == 0xC0) {
        *len = 2;
        cp = (*p & 0x1F) << 6;
        cp |= (p[1] & 0x3F);
        return cp;
    } else if ((*p & 0xF0) == 0xE0) {
        *len = 3;
        cp = (*p & 0x0F) << 12;
        cp |= (p[1] & 0x3F) << 6;
        cp |= (p[2] & 0x3F);
        return cp;
    } else if ((*p & 0xF8) == 0xF0) {
        *len = 4;
        cp = (*p & 0x07) << 18;
        cp |= (p[1] & 0x3F) << 12;
        cp |= (p[2] & 0x3F) << 6;
        cp |= (p[3] & 0x3F);
        return cp;
    }
    *len = 1;
    return *p; /* Fallback for invalid sequences. */
}

/* Check if codepoint is a variation selector (emoji style modifiers). */
static int isVariationSelector(uint32_t cp) {
    return cp == 0xFE0E || cp == 0xFE0F;  /* Text/emoji style */
}

/* Check if codepoint is a skin tone modifier. */
static int isSkinToneModifier(uint32_t cp) {
    return cp >= 0x1F3FB && cp <= 0x1F3FF;
}

/* Check if codepoint is Zero Width Joiner. */
static int isZWJ(uint32_t cp) {
    return cp == 0x200D;
}

/* Check if codepoint is a Regional Indicator (for flag emoji). */
static int isRegionalIndicator(uint32_t cp) {
    return cp >= 0x1F1E6 && cp <= 0x1F1FF;
}

/* Check if codepoint is a combining mark or other zero-width character. */
static int isCombiningMark(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F) ||   /* Combining Diacriticals */
           (cp >= 0x1AB0 && cp <= 0x1AFF) ||   /* Combining Diacriticals Extended */
           (cp >= 0x1DC0 && cp <= 0x1DFF) ||   /* Combining Diacriticals Supplement */
           (cp >= 0x20D0 && cp <= 0x20FF) ||   /* Combining Diacriticals for Symbols */
           (cp >= 0xFE20 && cp <= 0xFE2F);     /* Combining Half Marks */
}

/* Check if codepoint extends the previous character (doesn't start a new grapheme). */
static int isGraphemeExtend(uint32_t cp) {
    return isVariationSelector(cp) || isSkinToneModifier(cp) ||
           isZWJ(cp) || isCombiningMark(cp);
}

/* Decode the UTF-8 codepoint ending at position 'pos' (exclusive) and
 * return its value. Also sets *cplen to the byte length of the codepoint. */
static uint32_t utf8DecodePrev(const char *buf, size_t pos, size_t *cplen) {
    if (pos == 0) {
        *cplen = 0;
        return 0;
    }
    /* Scan backwards to find the start byte. */
    size_t i = pos;
    do {
        i--;
    } while (i > 0 && (pos - i) < 4 && ((unsigned char)buf[i] & 0xC0) == 0x80);
    *cplen = pos - i;
    size_t dummy;
    return utf8DecodeChar(buf + i, &dummy);
}

/* Given a buffer and a position, return the byte length of the grapheme
 * cluster before that position. A grapheme cluster includes:
 * - The base character
 * - Any following variation selectors, skin tone modifiers
 * - ZWJ sequences (emoji joined by Zero Width Joiner)
 * - Regional indicator pairs (flag emoji) */
static size_t utf8PrevCharLen(const char *buf, size_t pos) {
    if (pos == 0) return 0;

    size_t total = 0;
    size_t curpos = pos;

    /* First, get the last codepoint. */
    size_t cplen;
    uint32_t cp = utf8DecodePrev(buf, curpos, &cplen);
    if (cplen == 0) return 0;
    total += cplen;
    curpos -= cplen;

    /* If we're at an extending character, we need to find what it extends.
     * Keep going back through the grapheme cluster. */
    while (curpos > 0) {
        size_t prevlen;
        uint32_t prevcp = utf8DecodePrev(buf, curpos, &prevlen);
        if (prevlen == 0) break;

        if (isZWJ(prevcp)) {
            /* ZWJ joins two emoji. Include the ZWJ and continue to get
             * the preceding character. */
            total += prevlen;
            curpos -= prevlen;
            /* Now get the character before ZWJ. */
            prevcp = utf8DecodePrev(buf, curpos, &prevlen);
            if (prevlen == 0) break;
            total += prevlen;
            curpos -= prevlen;
            cp = prevcp;
            continue;  /* Check if there's more extending before this. */
        } else if (isGraphemeExtend(cp)) {
            /* Current cp is an extending character; include previous. */
            total += prevlen;
            curpos -= prevlen;
            cp = prevcp;
            continue;
        } else if (isRegionalIndicator(cp) && isRegionalIndicator(prevcp)) {
            /* Two regional indicators form a flag. But we need to be careful:
             * flags are always pairs, so only join if we're at an even boundary.
             * For simplicity, just join one pair. */
            total += prevlen;
            curpos -= prevlen;
            break;
        } else {
            /* No more extending; we've found the start of the cluster. */
            break;
        }
    }

    return total;
}

/* Given a buffer, position and total length, return the byte length of the
 * grapheme cluster at the current position. */
static size_t utf8NextCharLen(const char *buf, size_t pos, size_t len) {
    if (pos >= len) return 0;

    size_t total = 0;
    size_t curpos = pos;

    /* Get the first codepoint. */
    size_t cplen;
    uint32_t cp = utf8DecodeChar(buf + curpos, &cplen);
    total += cplen;
    curpos += cplen;

    int isRI = isRegionalIndicator(cp);

    /* Consume any extending characters that follow. */
    while (curpos < len) {
        size_t nextlen;
        uint32_t nextcp = utf8DecodeChar(buf + curpos, &nextlen);

        if (isZWJ(nextcp) && curpos + nextlen < len) {
            /* ZWJ: include it and the following character. */
            total += nextlen;
            curpos += nextlen;
            /* Get the character after ZWJ. */
            nextcp = utf8DecodeChar(buf + curpos, &nextlen);
            total += nextlen;
            curpos += nextlen;
            continue;  /* Check for more extending after the joined char. */
        } else if (isGraphemeExtend(nextcp)) {
            /* Variation selector, skin tone, combining mark, etc. */
            total += nextlen;
            curpos += nextlen;
            continue;
        } else if (isRI && isRegionalIndicator(nextcp)) {
            /* Second regional indicator for a flag pair. */
            total += nextlen;
            curpos += nextlen;
            isRI = 0;  /* Only pair once. */
            continue;
        } else {
            break;
        }
    }

    return total;
}

/* Return the display width of a Unicode codepoint. This is a heuristic
 * that works for most common cases:
 * - Control chars and zero-width: 0 columns
 * - Grapheme-extending chars (VS, skin tone, ZWJ): 0 columns
 * - ASCII printable: 1 column
 * - Wide chars (CJK, emoji, fullwidth): 2 columns
 * - Everything else: 1 column
 *
 * This is not a full wcwidth() implementation, but a minimal heuristic
 * that handles emoji and CJK characters reasonably well. */
static int utf8CharWidth(uint32_t cp) {
    /* Control characters and combining marks: zero width. */
    if (cp < 32 || (cp >= 0x7F && cp < 0xA0)) return 0;
    if (isCombiningMark(cp)) return 0;

    /* Grapheme-extending characters: zero width.
     * These modify the preceding character rather than taking space. */
    if (isVariationSelector(cp)) return 0;
    if (isSkinToneModifier(cp)) return 0;
    if (isZWJ(cp)) return 0;

    /* Wide character ranges - these display as 2 columns:
     * - CJK Unified Ideographs and Extensions
     * - Fullwidth forms
     * - Various emoji ranges */
    if (cp >= 0x1100 &&
        (cp <= 0x115F ||                      /* Hangul Jamo */
         cp == 0x2329 || cp == 0x232A ||      /* Angle brackets */
         (cp >= 0x231A && cp <= 0x231B) ||    /* Watch, Hourglass */
         (cp >= 0x23E9 && cp <= 0x23F3) ||    /* Various symbols */
         (cp >= 0x23F8 && cp <= 0x23FA) ||    /* Various symbols */
         (cp >= 0x25AA && cp <= 0x25AB) ||    /* Small squares */
         (cp >= 0x25B6 && cp <= 0x25C0) ||    /* Play/reverse buttons */
         (cp >= 0x25FB && cp <= 0x25FE) ||    /* Squares */
         (cp >= 0x2600 && cp <= 0x26FF) ||    /* Misc Symbols (sun, cloud, etc) */
         (cp >= 0x2700 && cp <= 0x27BF) ||    /* Dingbats (❤, ✂, etc) */
         (cp >= 0x2934 && cp <= 0x2935) ||    /* Arrows */
         (cp >= 0x2B05 && cp <= 0x2B07) ||    /* Arrows */
         (cp >= 0x2B1B && cp <= 0x2B1C) ||    /* Squares */
         cp == 0x2B50 || cp == 0x2B55 ||      /* Star, circle */
         (cp >= 0x2E80 && cp <= 0xA4CF &&
          cp != 0x303F) ||                    /* CJK ... Yi */
         (cp >= 0xAC00 && cp <= 0xD7A3) ||    /* Hangul Syllables */
         (cp >= 0xF900 && cp <= 0xFAFF) ||    /* CJK Compatibility Ideographs */
         (cp >= 0xFE10 && cp <= 0xFE1F) ||    /* Vertical forms */
         (cp >= 0xFE30 && cp <= 0xFE6F) ||    /* CJK Compatibility Forms */
         (cp >= 0xFF00 && cp <= 0xFF60) ||    /* Fullwidth Forms */
         (cp >= 0xFFE0 && cp <= 0xFFE6) ||    /* Fullwidth Signs */
         (cp >= 0x1F1E6 && cp <= 0x1F1FF) ||  /* Regional Indicators (flags) */
         (cp >= 0x1F300 && cp <= 0x1F64F) ||  /* Misc Symbols and Emoticons */
         (cp >= 0x1F680 && cp <= 0x1F6FF) ||  /* Transport and Map Symbols */
         (cp >= 0x1F900 && cp <= 0x1F9FF) ||  /* Supplemental Symbols */
         (cp >= 0x1FA00 && cp <= 0x1FAFF) ||  /* Chess, Extended-A */
         (cp >= 0x20000 && cp <= 0x2FFFF)))   /* CJK Extension B and beyond */
        return 2;

    return 1; /* Default: single width */
}

/* If s[] points at an ANSI CSI escape sequence (e.g. a color change like
 * ESC [ 1 ; 32 m), return its length in bytes. Otherwise return 0.
 *
 * The caller must have already verified that s[0] == ESC (0x1b). The
 * sequence layout follows ECMA-48: ESC '[' , parameter bytes (0x30-0x3f),
 * intermediate bytes (0x20-0x2f), and a final byte (0x40-0x7e). */
static size_t ansiEscapeLen(const char *s, size_t len) {
    size_t i;
    if (len < 2 || s[1] != '[') return 0;
    i = 2;
    while (i < len && (unsigned char)s[i] >= 0x30 && (unsigned char)s[i] <= 0x3f) i++;
    while (i < len && (unsigned char)s[i] >= 0x20 && (unsigned char)s[i] <= 0x2f) i++;
    if (i >= len || (unsigned char)s[i] < 0x40 || (unsigned char)s[i] > 0x7e) return 0;
    return i + 1;
}

/* Calculate the display width of a UTF-8 string of 'len' bytes.
 * This is used for cursor positioning in the terminal.
 * Handles grapheme clusters: characters joined by ZWJ contribute 0 width
 * after the first character in the sequence.
 * ANSI CSI escape sequences (e.g. color codes in the prompt) are treated
 * as zero-width. */
static size_t utf8StrWidth(const char *s, size_t len) {
    size_t width = 0;
    size_t i = 0;
    int after_zwj = 0;  /* Track if previous char was ZWJ */

    while (i < len) {
        size_t clen;
        uint32_t cp = utf8DecodeChar(s + i, &clen);

        /* Skip ANSI CSI escape sequences entirely: they produce no
         * glyph, so they must not contribute to the display width.
         * Checked before the ZWJ state so a stray ZWJ immediately
         * followed by ESC cannot swallow the ESC byte. */
        if (cp == 0x1b) {
            size_t skip = ansiEscapeLen(s + i, len - i);
            if (skip > 0) {
                i += skip;
                continue;
            }
        }

        if (after_zwj) {
            /* Character after ZWJ: don't add width, it's joined.
             * But do check for extending chars after it. */
            after_zwj = 0;
        } else {
            width += utf8CharWidth(cp);
        }

        /* Check if this is a ZWJ - next char will be joined. */
        if (isZWJ(cp)) {
            after_zwj = 1;
        }

        i += clen;
    }
    return width;
}

/* Return the display width of a single UTF-8 character at position 's'. */
static int utf8SingleCharWidth(const char *s, size_t len) {
    if (len == 0) return 0;
    size_t clen;
    uint32_t cp = utf8DecodeChar(s, &clen);
    return utf8CharWidth(cp);
}

enum KEY_ACTION{
	KEY_NULL = 0,	    /* NULL */
	CTRL_A = 1,         /* Ctrl+a */
	CTRL_B = 2,         /* Ctrl-b */
	CTRL_C = 3,         /* Ctrl-c */
	CTRL_D = 4,         /* Ctrl-d */
	CTRL_E = 5,         /* Ctrl-e */
	CTRL_F = 6,         /* Ctrl-f */
	CTRL_H = 8,         /* Ctrl-h */
	TAB = 9,            /* Tab */
	CTRL_K = 11,        /* Ctrl+k */
	CTRL_L = 12,        /* Ctrl+l */
	ENTER = 13,         /* Enter */
	CTRL_N = 14,        /* Ctrl-n */
	CTRL_P = 16,        /* Ctrl-p */
	CTRL_T = 20,        /* Ctrl-t */
	CTRL_U = 21,        /* Ctrl+u */
	CTRL_W = 23,        /* Ctrl+w */
	ESC = 27,           /* Escape */
	BACKSPACE = 127,    /* Backspace */
        CSI = 155           /* CSI ( ESC-[ ) */
};

/* ======================= Low level terminal handling ====================== */

int linenoiseWrite(struct linenoiseState *ls, const void *buf, size_t count)
{
    struct linenoiseReaderWriter *rw = &ls->reader_writer;
    DEBUG(stderr, "WRITE %ld @%d\n", count, ls->write.end);
    /* TODO: put this in statemachine write buffer */
    ls->write.end += rw->writer(rw->context, buf, count, NULL);
    return count;
}

int linenoiseWriteText(struct linenoiseState *ls, const void *buf, size_t count)
{
    struct linenoiseReaderWriter *rw = &ls->reader_writer;
    DEBUG(stderr, "WRITE %ld @%d\n", count, ls->write.end);
    /* TODO: put this in statemachine write buffer */
    for (size_t i = 0 ; i < count ; i++) {
        int err = 0;
        if (((uint8_t *)buf)[i] == 0x0d) {
            uint8_t NL[] = "\x1b[7m\xe2\x90\xa4\x1b[0m";
            int err = rw->writer(rw->context, (char *)NL, strlen(NL), NULL);
            ls->write.end += err;
        } else {
            err = rw->writer(rw->context, buf+i, 1, NULL);
            ls->write.end += err;
        }
    }
    return count;
}

/* Enable "mask mode". When it is enabled, instead of the input that
 * the user is typing, the terminal will just display a corresponding
 * number of asterisks, like "****". This is useful for passwords and other
 * secrets that should not be displayed. */
int linenoiseGetMaskMode(struct linenoiseState *ls) {
    return ls->maskmode;
}

void linenoiseMaskModeEnable(struct linenoiseState *ls) {
    ls->maskmode = 1;
}

/* Disable mask mode. */
void linenoiseMaskModeDisable(struct linenoiseState *ls) {
    ls->maskmode = 0;
}

/* Set if to use or not the multi line mode. */
void linenoiseSetMultiLine(struct linenoiseState *ls, int ml) {
    ls->mlmode = ml;
}

/* Clear the screen. Used to handle ctrl+l */
void linenoiseClearScreen(struct linenoiseState *ls) {
    if (linenoiseWrite(ls, "\x1b[H\x1b[2J",7) <= 0) {
    /* nothing to do, just to avoid warning. */
    }
}

/* Beep, used for completion when there is nothing to complete or when all
 * the choices were already shown. */
void linenoiseBeep(struct linenoiseState *ls) {
    (void)ls;
    //fprintf(stderr, "\x7");
    //fflush(stderr);
}

/* =========================== Line editing ================================= */

/* We define a very simple "append buffer" structure, that is an heap
 * allocated string where we can append to. This is useful in order to
 * write all the escape sequences in a buffer and flush them to the standard
 * output in a single call, to avoid flickering effects. */
struct abuf {
    char *b;
    int len;
};

static void abInit(struct abuf *ab) {
    ab->b = NULL;
    ab->len = 0;
}

static void abAppend(struct abuf *ab, const char *s, int len) {
    char *new = realloc(ab->b,ab->len+len);

    if (new == NULL) return;
    memcpy(new+ab->len,s,len);
    ab->b = new;
    ab->len += len;
}

static void abFree(struct abuf *ab) {
    free(ab->b);
}

struct linenoiseFolds {
    int count;
    struct linenoiseFold fold[LINENOISE_MAX_FOLDS];
};

/* Populate f with one fold reconstructed from a history entry. History stores
 * the real text, but not the original paste boundaries, so we reconstruct
 * an approximation of text we want to hide on the fly: if it is long or
 * contains newlines. */
int linenoiseBuildHistoryFold(struct linenoiseState *l, struct linenoiseFold *f) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    f->start = f->end = f->displaylen = 0;
    if (l->len == 0 || l->maskmode) return 0;
    if (!linenoiseShouldFoldText(l->buf,l->len)) return 0;

    f->start = 0;
    f->end = l->len;
    if (l->len > PASTE_FOLD_CONTEXT*2) {
        size_t pos = 0, chars = 0;
        int nl = 0;

        /* We leave (if possible) a few chars on
         * the start before the fold, to give context. */
        while (pos < l->len && chars < PASTE_FOLD_CONTEXT) {
            size_t step = utf8NextCharLen(l->buf,pos,l->len);
            if (step == 0 || pos + step > l->len) break;
            if (l->buf[pos] == '\n') nl = 1;
            pos += step;
            chars++;
        }
        f->start = nl ? 0 : pos;

        /* And also on the end side. */
        pos = l->len;
        chars = 0;
        nl = 0;
        while (pos > 0 && chars < PASTE_FOLD_CONTEXT) {
            size_t step = utf8PrevCharLen(l->buf,pos);
            if (step == 0 || step > pos) break;
            pos -= step;
            if (l->buf[pos] == '\n') nl = 1;
            chars++;
        }
        f->end = nl ? l->len : pos;
        if (f->start >= f->end) {
            f->start = 0;
            f->end = l->len;
        }
    }
    linenoiseFoldSetRenderedText(f,l->buf);
    return 1;
}

/* Return the number of logical lines in the range. */
static size_t foldCountLines(const char *buf, size_t len) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    size_t lines = 1, j;
    for (j = 0; j < len; j++) {
        if (buf[j] == '\n') lines++;
    }
    return lines;
}

/* Return true if the text should be folded: if it contains newlines or is at
 * least PASTE_FOLD_THRESHOLD bytes long. */
int linenoiseShouldFoldText(const char *buf, size_t len) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    return memchr(buf, '\n', len) != NULL || len >= PASTE_FOLD_THRESHOLD;
}

/* Fill f->display with the text shown instead of the folded range. */
void linenoiseFoldSetRenderedText(struct linenoiseFold *f, const char *buf) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    size_t hidden = f->end - f->start;
    size_t lines = foldCountLines(buf + f->start, hidden);
    int n;

    if (lines > 1)
        n = snprintf(f->display,sizeof(f->display),"[... %zu pasted lines ...]",lines);
    else
        n = snprintf(f->display,sizeof(f->display),"[... %zu pasted chars ...]",hidden);
    if (n < 0) n = 0;
    f->displaylen = (size_t)n;
}

/* Populate fs with the folds to render for the current buffer. As a side
 * effect, the rendered text of each fold is updated. Return 1 if folding
 * should be used, or 0 if the buffer should be rendered as-is. */
static int linenoiseGetRenderFolds(struct linenoiseState *l, struct linenoiseFolds *fs) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    int j;

    fs->count = 0;
    if (l->len == 0 || l->maskmode) return 0;

    for (j = 0; j < l->fold_count; j++) {
        struct linenoiseFold *f;
        size_t start = l->fold_start[j];
        size_t end = l->fold_end[j];

        if (start >= end || end > l->len) continue;
        f = fs->fold + fs->count++;
        f->start = start;
        f->end = end;
        linenoiseFoldSetRenderedText(f,l->buf);
    }
    return fs->count != 0;
}

/* Return the freshly allocated string content that is actually displayed in
 * the user prompt. It can be the actual edited line, or a special version
 * where pasted or multiline history ranges are replaced by their folded
 * "[...]" style versions. outpos is l->pos translated into this rendered
 * buffer. */
static int linenoiseRenderBuffer(struct linenoiseState *l, char **out, size_t *outlen, size_t *outpos) {
    struct linenoiseFolds fs;
    size_t len, pos, src, dst;
    char *r;
    int j, pos_set = 0;
    int newlines = 0;

    for (int i = 0 ; i < l->len ; i++) {
        if (l->buf[i] == '\r') newlines++;
    }
    /* Skip foldes for now */
    char NL[] = "\x1b[7m\xe2\x90\xa4\x1b[0m";
    
    DEBUG(stderr, "%s:%d %d\n", __FUNCTION__, __LINE__, newlines);
    r = malloc(l->len+1+newlines*strlen(NL));
    if (r == NULL) return -1;
    pos = l->pos;
    for (int i = 0, w = 0; i < l->len ; i++) {
        if (l->buf[i] == '\r') {
            memcpy(r+i,NL,strlen(NL));
            w += strlen(NL);
            if (i <= pos) pos += strlen(NL) - 1;
        } else {
            r[w++] = l->buf[i];
        }
        r[w] = '\0';
    }
    *out = r;
    *outlen = l->len+1+newlines*strlen(NL);
    *outpos = pos;
    DEBUG(stderr, "%s:%d %d\n", __FUNCTION__, __LINE__, newlines);
    return 0;

    /* Gaps are copied as-is, folded ranges are replaced by their markers.
     * The bytes inside each [start,end) range stay in l->buf but are not
     * emitted to the terminal. */
    len = l->len;
    for (j = 0; j < fs.count; j++) {
        struct linenoiseFold *f = fs.fold+j;
        len -= f->end - f->start;
        len += f->displaylen;
    }
    r = malloc(len+1);
    if (r == NULL) return -1;

    src = dst = 0;
    pos = 0;
    for (j = 0; j < fs.count; j++) {
        struct linenoiseFold *f = fs.fold+j;
        size_t gap = f->start - src;

        if (!pos_set && l->pos <= f->start) {
            pos = dst + (l->pos - src);
            pos_set = 1;
        }
        memcpy(r+dst,l->buf+src,gap);
        dst += gap;

        if (!pos_set && l->pos < f->end) {
            pos = dst + f->displaylen;
            pos_set = 1;
        }
        memcpy(r+dst,f->display,f->displaylen);
        dst += f->displaylen;
        if (!pos_set && l->pos == f->end) {
            pos = dst;
            pos_set = 1;
        }
        src = f->end;
    }
    if (!pos_set) pos = dst + (l->pos - src);
    memcpy(r+dst,l->buf+src,l->len-src);
    r[len] = '\0';

    *out = r;
    *outlen = len;
    *outpos = pos;
    return 0;
}

/* Return the number of bytes to move right from pos. If pos is at the start of
 * a folded range, the whole hidden range is skipped by one cursor movement. */
static size_t linenoiseEditNextLen(struct linenoiseState *l, size_t pos) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    struct linenoiseFolds fs;
    int j;

    if (linenoiseGetRenderFolds(l,&fs)) {
        for (j = 0; j < fs.count; j++) {
            if (pos == fs.fold[j].start)
                return fs.fold[j].end - fs.fold[j].start;
        }
    }
    return utf8NextCharLen(l->buf,pos,l->len);
}

/* Return the number of bytes to move left from pos. If pos is at the end of a
 * folded range, the whole hidden range is skipped by one cursor movement. */
static size_t linenoiseEditPrevLen(struct linenoiseState *l, size_t pos) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    struct linenoiseFolds fs;
    int j;

    if (linenoiseGetRenderFolds(l,&fs)) {
        for (j = 0; j < fs.count; j++) {
            if (pos == fs.fold[j].end)
                return fs.fold[j].end - fs.fold[j].start;
        }
    }
    return utf8PrevCharLen(l->buf,pos);
}

/* Add a fold range, keeping the array sorted by start offset. */
void linenoiseFoldAdd(struct linenoiseState *l, size_t start, size_t end) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    int j;

    if (start >= end || l->fold_count == LINENOISE_MAX_FOLDS) return;
    j = l->fold_count;
    while (j > 0 && start < l->fold_start[j-1]) {
        l->fold_start[j] = l->fold_start[j-1];
        l->fold_end[j] = l->fold_end[j-1];
        j--;
    }
    l->fold_start[j] = start;
    l->fold_end[j] = end;
    l->fold_count++;
}

/* Clear all remembered fold ranges. */
void linenoiseFoldClear(struct linenoiseState *l) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    l->fold_count = 0;
}

/* Remove one remembered fold range. */
static void linenoiseFoldRemove(struct linenoiseState *l, int j) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    memmove(l->fold_start+j,l->fold_start+j+1,
            sizeof(size_t)*(l->fold_count-j-1));
    memmove(l->fold_end+j,l->fold_end+j+1,
            sizeof(size_t)*(l->fold_count-j-1));
    l->fold_count--;
}

/* Return true if [pos,pos+len) overlaps any folded range. */
static int linenoiseRangeOverlapsFold(struct linenoiseState *l, size_t pos, size_t len) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    size_t end = pos + len;
    int j;

    for (j = 0; j < l->fold_count; j++) {
        if (end > l->fold_start[j] && pos < l->fold_end[j])
            return 1;
    }
    return 0;
}

/* Adjust fold ranges after an insertion. If insertion somehow lands inside a
 * fold, remove that fold because it no longer maps to an unchanged range. */
static void linenoiseAdjustFoldsAfterInsert(struct linenoiseState *l, size_t pos, size_t len) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    int j = 0;

    while (j < l->fold_count) {
        if (pos <= l->fold_start[j]) {
            l->fold_start[j] += len;
            l->fold_end[j] += len;
            j++;
        } else if (pos < l->fold_end[j]) {
            linenoiseFoldRemove(l,j);
        } else {
            j++;
        }
    }
}

/* Adjust fold ranges after a deletion. If deletion overlaps a fold, remove
 * that fold because it no longer maps to an unchanged range. */
static void linenoiseAdjustFoldsAfterDelete(struct linenoiseState *l, size_t pos, size_t len) {
    DEBUG(stderr, "%s:%d\n", __FUNCTION__, __LINE__);
    size_t end = pos + len;
    int j = 0;

    while (j < l->fold_count) {
        if (end <= l->fold_start[j]) {
            l->fold_start[j] -= len;
            l->fold_end[j] -= len;
            j++;
        } else if (pos >= l->fold_end[j]) {
            j++;
        } else {
            linenoiseFoldRemove(l,j);
        }
    }
}

/* Helper of refreshSingleLine() and refreshMultiLine() to show hints
 * to the right of the prompt. Now uses display widths for proper UTF-8. */
void refreshShowHints(struct abuf *ab, struct linenoiseState *l, int pwidth, size_t bufwidth) {
    if (hintsCallback) {
        char seq[64];
        int color = -1, bold = 0;
        char *hint;

        if (pwidth + bufwidth >= l->cols) return;
        hint = hintsCallback(l->buf,&color,&bold);
        if (hint) {
            size_t hintlen = strlen(hint);
            size_t hintwidth = utf8StrWidth(hint, hintlen);
            size_t hintmaxwidth = l->cols - (pwidth + bufwidth);
            /* Truncate hint to fit, respecting UTF-8 boundaries. */
            if (hintwidth > hintmaxwidth) {
                size_t i = 0, w = 0;
                while (i < hintlen) {
                    size_t clen = utf8NextCharLen(hint, i, hintlen);
                    int cwidth = utf8SingleCharWidth(hint + i, clen);
                    if (w + cwidth > hintmaxwidth) break;
                    w += cwidth;
                    i += clen;
                }
                hintlen = i;
            }
            if (bold == 1 && color == -1) color = 37;
            if (color != -1 || bold != 0)
                snprintf(seq,64,"\033[%d;%d;49m",bold,color);
            else
                seq[0] = '\0';
            abAppend(ab,seq,strlen(seq));
            abAppend(ab,hint,hintlen);
            if (color != -1 || bold != 0)
                abAppend(ab,"\033[0m",4);
            /* Call the function to free the hint returned. */
            if (freeHintsCallback) freeHintsCallback(hint);
        }
    }
}

/* Single line low level line refresh.
 *
 * Rewrite the currently edited line accordingly to the buffer content,
 * cursor position, and number of columns of the terminal.
 *
 * Flags is REFRESH_* macros. The function can just remove the old
 * prompt, just write it, or both.
 *
 * This function is UTF-8 aware and uses display widths (not byte counts)
 * for cursor positioning and horizontal scrolling. */
static void refreshSingleLine(struct linenoiseState *l, int flags) {
    char seq[64];
    size_t pwidth = utf8StrWidth(l->prompt, l->plen); /* Prompt display width */
    char *render = NULL;
    char *buf;
    size_t len;             /* Byte length of buffer to display */
    size_t pos;             /* Byte position of cursor in display buffer */
    size_t poscol;          /* Display column of cursor */
    size_t lencol;          /* Display width of buffer */
    size_t fullwidth;        /* Display width before horizontal trimming. */
    struct abuf ab;

    DEBUG(stderr, "%s\n", __FUNCTION__);
    if (linenoiseRenderBuffer(l,&render,&len,&pos) == -1) return;
    buf = render;

    /* Calculate the display width up to cursor and total display width. */
    poscol = utf8StrWidth(buf, pos);
    lencol = utf8StrWidth(buf, len);
    fullwidth = lencol;

    /* Scroll the buffer horizontally if cursor is past the right edge.
     * We need to trim full UTF-8 characters from the left until the
     * cursor position fits within the terminal width. */
    while (pwidth + poscol >= l->cols) {
        size_t clen = utf8NextCharLen(buf, 0, len);
        int cwidth = utf8SingleCharWidth(buf, clen);
        buf += clen;
        len -= clen;
        pos -= clen;
        poscol -= cwidth;
        lencol -= cwidth;
    }

    /* Trim from the right if the line still doesn't fit. */
    while (pwidth + lencol > l->cols) {
        size_t clen = utf8PrevCharLen(buf, len);
        int cwidth = utf8SingleCharWidth(buf + len - clen, clen);
        len -= clen;
        lencol -= cwidth;
    }

    abInit(&ab);
    /* Cursor to left edge */
    snprintf(seq,sizeof(seq),"\r");
    abAppend(&ab,seq,strlen(seq));

    if (flags & REFRESH_WRITE) {
        /* Write the prompt and the current buffer content */
        abAppend(&ab,l->prompt,l->plen);
        if (l->maskmode == 1) {
            /* In mask mode, we output one '*' per UTF-8 character, not byte */
            size_t i = 0;
            while (i < len) {
                abAppend(&ab,"*",1);
                i += utf8NextCharLen(buf, i, len);
            }
        } else {
            abAppend(&ab,buf,len);
        }
        /* Show hints if any. */
        refreshShowHints(&ab,l,pwidth,fullwidth);
    }

    /* Erase to right */
    snprintf(seq,sizeof(seq),"\x1b[0K");
    abAppend(&ab,seq,strlen(seq));

    if (flags & REFRESH_WRITE) {
        /* Move cursor to original position (using display column, not byte). */
        snprintf(seq,sizeof(seq),"\r\x1b[%dC", (int)(poscol+pwidth));
        abAppend(&ab,seq,strlen(seq));
    }

    if (linenoiseWrite(l,ab.b,ab.len) == -1) {} /* Can't recover from write error. */
    abFree(&ab);
    free(render);
}

/* Multi line low level line refresh.
 *
 * Rewrite the currently edited line accordingly to the buffer content,
 * cursor position, and number of columns of the terminal.
 *
 * Flags is REFRESH_* macros. The function can just remove the old
 * prompt, just write it, or both.
 *
 * This function is UTF-8 aware and uses display widths for positioning. */
static void refreshMultiLine(struct linenoiseState *l, int flags) {
    char seq[64];
    size_t pwidth = utf8StrWidth(l->prompt, l->plen);  /* Prompt display width */
    char *render = NULL;
    size_t render_len, render_pos;
    size_t bufwidth;
    size_t poswidth;
    int rows; /* rows used by current rendered buffer. */
    int rpos = l->oldrpos;   /* cursor relative row from previous refresh. */
    int rpos2; /* rpos after refresh. */
    int col; /* column position, zero-based. */
    int old_rows = l->oldrows;
    int j;
    struct abuf ab;

    if (linenoiseRenderBuffer(l,&render,&render_len,&render_pos) == -1) return;
    bufwidth = utf8StrWidth(render, render_len);
    poswidth = utf8StrWidth(render, render_pos);
    rows = (pwidth+bufwidth+l->cols-1)/l->cols;
    l->oldrows = rows;

    /* First step: clear all the lines used before. To do so start by
     * going to the last row. */
    abInit(&ab);

    if (flags & REFRESH_CLEAN) {
        if (old_rows-rpos > 0) {
            snprintf(seq,64,"\x1b[%dB", old_rows-rpos);
            abAppend(&ab,seq,strlen(seq));
        }

        /* Now for every row clear it, go up. */
        for (j = 0; j < old_rows-1; j++) {
            snprintf(seq,64,"\r\x1b[0K\x1b[1A");
            abAppend(&ab,seq,strlen(seq));
        }
    }

    if (flags & REFRESH_ALL) {
        /* Clean the top line. */
        snprintf(seq,64,"\r\x1b[0K");
        abAppend(&ab,seq,strlen(seq));
    }

    if (flags & REFRESH_WRITE) {
        /* Write the prompt and the current buffer content */
        abAppend(&ab,l->prompt,l->plen);
        if (l->maskmode == 1) {
            /* In mask mode, output one '*' per UTF-8 character, not byte */
            size_t i = 0;
            while (i < render_len) {
                abAppend(&ab,"*",1);
                i += utf8NextCharLen(render, i, render_len);
            }
        } else {
            abAppend(&ab,render,render_len);
        }

        /* Show hints if any. */
        refreshShowHints(&ab,l,pwidth,bufwidth);

        /* If we are at the very end of the screen with our prompt, we need to
         * emit a newline and move the prompt to the first column. */
        if (l->pos &&
            render_pos == render_len &&
            (poswidth+pwidth) % l->cols == 0)
        {
            abAppend(&ab,"\n",1);
            snprintf(seq,64,"\r");
            abAppend(&ab,seq,strlen(seq));
            rows++;
            if (rows > (int)l->oldrows) l->oldrows = rows;
        }

        /* Move cursor to right position. */
        rpos2 = (pwidth+poswidth+l->cols)/l->cols; /* Current cursor relative row */

        /* Go up till we reach the expected position. */
        if (rows-rpos2 > 0) {
            snprintf(seq,64,"\x1b[%dA", rows-rpos2);
            abAppend(&ab,seq,strlen(seq));
        }

        /* Set column. */
        col = (pwidth+poswidth) % l->cols;
        if (col)
            snprintf(seq,64,"\r\x1b[%dC", col);
        else
            snprintf(seq,64,"\r");
        abAppend(&ab,seq,strlen(seq));
    }

    l->oldpos = l->pos;
    if (flags & REFRESH_WRITE) l->oldrpos = rpos2;

    if (linenoiseWriteText(l,ab.b,ab.len) == -1) {
        /* Can't recover from write error. */
    }
    abFree(&ab);
    free(render);
}

/* Calls the two low level functions refreshSingleLine() or
 * refreshMultiLine() according to the selected mode. */
void linenoiseRefreshLineWithFlags(struct linenoiseState *l, int flags) {
    if (l->mlmode)
        refreshMultiLine(l,flags);
    else
        refreshSingleLine(l,flags);
}

/* Utility function to avoid specifying REFRESH_ALL all the times. */
void linenoiseRefreshLine(struct linenoiseState *l) {
    linenoiseRefreshLineWithFlags(l,REFRESH_ALL);
}

/* Hide the current line, when using the multiplexing API. */
void linenoiseHide(struct linenoiseState *l) {
    if (l->mlmode)
        refreshMultiLine(l,REFRESH_CLEAN);
    else
        refreshSingleLine(l,REFRESH_CLEAN);
}

/* Show the current line, when using the multiplexing API. */
void linenoiseShow(struct linenoiseState *l) {
    if (l->in_completion) {
        linenoiseRefreshLineWithCompletion(l,NULL,REFRESH_WRITE);
    } else {
        linenoiseRefreshLineWithFlags(l,REFRESH_WRITE);
    }
}

/* Grow the editing buffer if this state owns a growable buffer. Only the
 * blocking linenoise() API sets buflen_max: the multiplexing API still uses
 * the caller-provided fixed buffer. */
int linenoiseEditGrow(struct linenoiseState *l, size_t needed) {
    size_t newlen;
    char *newbuf;

    if (needed <= l->buflen) return 0;

    /* buflen_max is zero when the caller provided a fixed buffer, as in the
     * multiplexing API: in that case there is nothing we can grow. */
    if (l->buflen_max == 0 || needed > l->buflen_max) return -1;

    /* Grow exponentially, but stop at the configured maximum before the
     * doubling would overflow or go past it. */
    newlen = l->buflen ? l->buflen : 16;
    while (newlen < needed) {
        if (newlen > l->buflen_max/2) {
            newlen = l->buflen_max;
            break;
        }
        newlen *= 2;
    }
    if (newlen < needed || newlen == SIZE_MAX) return -1;

    /* Allocate one extra byte for the nul terminator. */
    newbuf = realloc(l->buf,newlen+1);
    if (newbuf == NULL) return -1;
    l->buf = newbuf;
    l->buflen = newlen;
    return 0;
}

/* Insert bytes into l->buf without repainting the prompt. The paste path uses
 * this to first store the real pasted bytes, then mark their range as folded,
 * and only then refresh so raw pasted newlines are never printed directly. */
static int linenoiseEditInsertNoRefresh(struct linenoiseState *l, const char *c, size_t clen) {
    size_t insert_pos = l->pos;

    if (clen > SIZE_MAX-l->len || linenoiseEditGrow(l,l->len+clen) == -1)
        return -1;

    if (l->len == l->pos) {
        memcpy(l->buf+l->pos,c,clen);
    } else {
        memmove(l->buf+l->pos+clen,l->buf+l->pos,l->len-l->pos);
        memcpy(l->buf+l->pos,c,clen);
    }
    l->pos += clen;
    l->len += clen;
    l->buf[l->len] = '\0';
    linenoiseAdjustFoldsAfterInsert(l,insert_pos,clen);
    return 0;
}

/* Insert the character(s) 'c' of length 'clen' at cursor current position.
 * This handles both single-byte ASCII and multi-byte UTF-8 sequences.
 *
 * On error writing to the terminal -1 is returned, otherwise 0. */
int linenoiseEditInsert(struct linenoiseState *l, const char *c, size_t clen) {
    if (l->len == l->pos) {
        int needs_refresh = memchr(c, '\n', clen) != NULL ||
                             memchr(c, '\r', clen) != NULL;

        if (linenoiseEditInsertNoRefresh(l,c,clen) == -1) return 0;
        if (!needs_refresh && !l->mlmode && !hintsCallback &&
            (l->maskmode || l->fold_count == 0))
        {
            size_t bufwidth = utf8StrWidth(l->buf,l->len);
            if (utf8StrWidth(l->prompt,l->plen)+bufwidth < l->cols) {
                /* Avoid a full update of the line in the trivial case:
                 * single-width char, no hints, fits in one line. */
                if (l->maskmode == 1) {
                    if (linenoiseWriteText(l,"*",1) == -1) return -1;
                } else {
                    if (linenoiseWriteText(l,c,clen) == -1) return -1;
                }
                return 0;
            }
        }
        linenoiseRefreshLine(l);
    } else {
        if (linenoiseEditInsertNoRefresh(l,c,clen) == -1) return 0;
        linenoiseRefreshLine(l);
    }
    return 0;
}

/* Move cursor on the left. Moves by one UTF-8 character, not byte. */
void linenoiseEditMoveLeft(struct linenoiseState *l) {
    if (l->pos > 0) {
        l->pos -= linenoiseEditPrevLen(l, l->pos);
        linenoiseRefreshLine(l);
    }
}

/* Move cursor on the right. Moves by one UTF-8 character, not byte. */
void linenoiseEditMoveRight(struct linenoiseState *l) {
    if (l->pos != l->len) {
        l->pos += linenoiseEditNextLen(l, l->pos);
        linenoiseRefreshLine(l);
    }
}

/* Move cursor to the start of the line. */
void linenoiseEditMoveHome(struct linenoiseState *l) {
    if (l->pos != 0) {
        l->pos = 0;
        linenoiseRefreshLine(l);
    }
}

/* Move cursor to the end of the line. */
void linenoiseEditMoveEnd(struct linenoiseState *l) {
    if (l->pos != l->len) {
        l->pos = l->len;
        linenoiseRefreshLine(l);
    }
}

/* Delete the character at the right of the cursor without altering the cursor
 * position. Basically this is what happens with the "Delete" keyboard key.
 * Now handles multi-byte UTF-8 characters. */
void linenoiseEditDelete(struct linenoiseState *l) {
    if (l->len > 0 && l->pos < l->len) {
        size_t clen = linenoiseEditNextLen(l, l->pos);
        linenoiseAdjustFoldsAfterDelete(l,l->pos,clen);
        memmove(l->buf+l->pos, l->buf+l->pos+clen, l->len-l->pos-clen);
        l->len -= clen;
        l->buf[l->len] = '\0';
        linenoiseRefreshLine(l);
    }
}

/* Backspace implementation. Deletes the UTF-8 character before the cursor. */
void linenoiseEditBackspace(struct linenoiseState *l) {
    if (l->pos > 0 && l->len > 0) {
        size_t clen = linenoiseEditPrevLen(l, l->pos);
        linenoiseAdjustFoldsAfterDelete(l,l->pos-clen,clen);
        memmove(l->buf+l->pos-clen, l->buf+l->pos, l->len-l->pos);
        l->pos -= clen;
        l->len -= clen;
        l->buf[l->len] = '\0';
        linenoiseRefreshLine(l);
    }
}

/* Delete the previous word, maintaining the cursor at the start of the
 * current word. Handles UTF-8 by moving character-by-character. */
void linenoiseEditDeletePrevWord(struct linenoiseState *l) {
    size_t old_pos = l->pos;
    size_t diff;

    /* Skip spaces before the word (move backwards by UTF-8 chars). */
    while (l->pos > 0 && l->buf[l->pos-1] == ' ')
        l->pos -= linenoiseEditPrevLen(l, l->pos);
    /* Skip non-space characters (move backwards by UTF-8 chars). */
    while (l->pos > 0 && l->buf[l->pos-1] != ' ')
        l->pos -= linenoiseEditPrevLen(l, l->pos);
    diff = old_pos - l->pos;
    linenoiseAdjustFoldsAfterDelete(l,l->pos,diff);
    memmove(l->buf+l->pos, l->buf+old_pos, l->len-old_pos+1);
    l->len -= diff;
    linenoiseRefreshLine(l);
}

struct linenoiseState *linenoiseCreate(struct linenoiseCreate args)
{
    struct linenoiseState *result;

    /* Using calloc to get zeroed memory */
    result = calloc(1, sizeof(struct linenoiseState));
    if (result != NULL) {
        result->state = IDLE;
        result->reader_writer = args.readerWriter;
        result->write.length = sizeof(result->write.buf);
        result->prompt = args.prompt;
        result->plen = strlen(args.prompt);
        result->cols = args.columns;
        result->buf = args.read_buffer;
        result->buflen = args.read_buffer_length;
        if (result->reader_writer.create) {
            result->reader_writer.create(result->reader_writer.context, result);
        }
    }
    return result;
}

void linenoiseDestroy(struct linenoiseState *ls)
{
    if (ls->reader_writer.destroy) {
        ls->reader_writer.destroy(ls->reader_writer.context, ls);
    }
    free(ls);
}

static void consume_error(
    char *message,
    uint8_t ch,
    enum linenoiseCurrentState state)
{
    DEBUG(stderr, "%s (ch: %02x, state: %02x )\n", message, ch, state);
    (void)message;
    (void)ch;
    (void)state;
}


static void consume_char(struct linenoiseState *ls, uint8_t ch)
{
    enum linenoiseCurrentState state = ls->state;
    for (;;) { /* Poor man's goto avoidance */
        if (state == IDLE) {
            ls->code_point.pos = 0;
            ls->code_point.length = 0;
            ls->command.pos = 0;
            if ((ch & 0xe0) == 0xc0) { /* 110xxxxx: 2-byte seq */
                ls->code_point.length = 2; state = UTF8;
                continue;
            } else if ((ch & 0xf0) == 0xe0) { /* 1110xxxx: 3-byte seq */
                ls->code_point.length = 3; state = UTF8;
                continue;
            } else if ((ch & 0xf8) == 0xf0) { /* 11110xxx: 4-byte seq */
                ls->code_point.length = 4; state = UTF8;
                continue;
            } else if (ch == 0x1b) {
                state = ESCAPE;
                continue;
            } else if (ch < 0x20 || ch == 0x7f) {
                ls->command.buf[ls->command.pos++] = ch;
                ls->command.buf[ls->command.pos] = 0;
                state = READ_DONE;
            } else if ((ch & 0x80) == 0x80) {
                consume_error("Ignoring eight bit character in IDLE",
                              ch, state);
            } else {
                ls->code_point.buf[ls->code_point.pos++] = ch;
                state = READ_DONE;
            }
            break;
        } 

        /* UTF8 handling */
        if (state == UTF8) {
            if ((ch & 0x80) != 0x80) {
                consume_error("Unexpected character in UTF", ch, state);
                state = IDLE;
            } else if (ls->code_point.pos < ls->code_point.length) {
                ls->code_point.buf[ls->code_point.pos++] = ch;
                if (ls->code_point.pos == ls->code_point.length) {
                    state = READ_DONE;
                }
            }
            break;
        }

        /* Escape handling */
        if (ESCAPE <= state && state <= ESCAPE_INT) {
            ls->command.buf[ls->command.pos++] = ch;
            if (state == ESCAPE && ls->command.pos == 1) {
                /* The bare escape */
            } else if (state == ESCAPE && ls->command.pos == 2 && ch == '[') {
                /* Eight bit CSI */
                ls->command.pos--;
                ls->command.buf[0] = 0x9b;
                state = ESCAPE_CSI;
            } else if (ESCAPE_CSI <= state && state <= ESCAPE_PAR &&
                       0x30 <= ch && ch <= 0x3f) {
                /* Parameter bytes,  range 0x30–0x3f, ASCII:
                 *   '0' – '9' ':' ';' '<' '=' '>' '?' ')' */
                state = ESCAPE_PAR;
            } else if ((ESCAPE_PAR <= state && state <= ESCAPE_INT) &&
                       0x20 <= ch && ch <= 0x2f) {
                /* Intermediate bytes, range 0x20–0x2f, ASCII:
                 *   '!' '"' '#' '$' '%' '&' ''' '(' ')' '*' '+' ','
                 *   '-' '.' '/' */
                state = ESCAPE_INT;
            } else if (0x40 <= ch && ch <= 0x7e) {
                /* Final byte, range 0x40–0x7E, ASCII
                 *   '@' 'A' – 'Z' '[' '\' ']' '^' '_' '`' 'a' – 'z'
                 *   '{' '|' '}' '~'*/
                ls->command.buf[ls->command.pos] = 0;
                state = READ_DONE;
            } else if (state == ESCAPE && ls->command.pos == 2) {
                DEBUG(stderr, "ESCAPE %02x %02x\n", ls->command.buf[0],
                      ls->command.buf[1]);
                if (ls->command.buf[1] == 0x0d) {
                    ls->code_point.buf[ls->code_point.pos++] = '\x0d';
                    ls->command.pos = 0;
                } else {
                    /* Bare escape, save current ch as readahed */
                    ls->readahead = 0x1000 | ch;
                    ls->command.buf[ls->command.pos] = 0;
                }
                state = READ_DONE;
            } else {
                /* Throw away invalid escape sequence and restart */
                consume_error("Purging unexpected ESCAPE sequence", ch, state);
                state = IDLE;
                continue;
            }
            break;
        }

        consume_error("Unhandled character/state", ch, state);
    }
    ls->state = state;
}

int handle_code_point(struct linenoiseState *ls)
{
  DEBUG(stderr, "\rCODE_POINT ");
  for (int i = 0 ; i < ls->code_point.pos ; i++) {
    DEBUG(stderr, "0x%02x ", ls->code_point.buf[i]);
  }
  DEBUG(stderr, "\n");
  if (ls->bracketed_paste) {
      linenoiseEditInsertNoRefresh(
          ls, (char*)ls->code_point.buf, ls->code_point.pos);
  } else {
      linenoiseEditInsert(ls, (char*)ls->code_point.buf, ls->code_point.pos);
  }
  return 0;
}

int handle_command(struct linenoiseState *ls)
{
    DEBUG(stderr, "\rCOMMAND ");
    for (int i = 0 ; i < ls->command.pos ; i++) {
        DEBUG(stderr, "0x%02x ", ls->command.buf[i]);
    }
    for (int i = 0 ; i < ls->command.pos ; i++) {
        uint8_t ch = ls->command.buf[i];
        if (ch < 32 || ch >= 127) ch ='.';
        DEBUG(stderr, "%c", ch);
    }
    DEBUG(stderr, "\n");
    if (ls->bracketed_paste) {
        /* Special handling in bracketed paste */
        if (ls->command.buf[0] == CTRL_C) {
            ls->bracketed_paste = 0;
            errno = EAGAIN;
            ls->state = EXIT;
        } else if (memcmp(ls->command.buf, "\x9b" "201~", 5) == 0) {
            //linenoiseFoldClear(ls);
            if (linenoiseShouldFoldText(ls->buf, ls->pos)) {
                DEBUG(stderr, "FOLD\n");
                linenoiseFoldAdd(ls, ls->brack_start, ls->pos);
            }
            linenoiseRefreshLine(ls);
            ls->bracketed_paste = 0;
        } else if (ls->command.buf[0] == 0x0d || ls->command.buf[0] == 0x0a) {
            /* Insert a newline */
            DEBUG(stderr, "Bracketed %d\n", ls->bracketed_paste);
            linenoiseEditInsertNoRefresh(ls, "\x0d", 1);
        }
        goto out;
    }
    switch (ls->command.buf[0]) {
        case TAB: {
            /* TODO: autocomplete */
        } break;
        case ENTER: {
            DEBUG(stderr, "HISTORYLEN %d\n", linenoise_history_len);
            if (linenoise_history_len > 0) {
                linenoise_history_len--;
                DEBUG(stderr, "HISTORYLEN %d\n", linenoise_history_len);
                free(linenoise_history[linenoise_history_len]);
            }
            if (ls->mlmode) linenoiseEditMoveEnd(ls);
            if (hintsCallback) {
                /* Force a refresh without hints to leave the previous
                 * line as the user typed it after a newline. */
                linenoiseHintsCallback *hc = hintsCallback;
                hintsCallback = NULL;
                linenoiseRefreshLine(ls);
                hintsCallback = hc;
            }
            ls->state = RESULT;
            /* TODO: return strdup(ls->buf); */
        } break;
        case CTRL_C: {
            errno = EAGAIN;
            ls->state = EXIT;
            /* TODO: return NULL; */
        } break;
        case BACKSPACE:
        case CTRL_H: {
            linenoiseEditBackspace(ls);
        } break;
        case CTRL_D: {
            /* ctrl-d, remove char at right of cursor, or if the
               line is empty, act as end-of-file. */
            if (ls->len > 0) {
                linenoiseEditDelete(ls);
            } else {
                linenoise_history_len--;
                free(linenoise_history[linenoise_history_len]);
                errno = ENOENT;
                /* TODO: return NULL; */
            }
        } break;
        case CTRL_T: {
            /* ctrl-t, swaps current character with previous. */
            /* Handle UTF-8: swap the two UTF-8 characters around cursor. */
            if (ls->pos > 0 && ls->pos < ls->len) {
                char tmp[32];
                size_t prevlen = linenoiseEditPrevLen(ls, ls->pos);
                size_t currlen = linenoiseEditNextLen(ls, ls->pos);
                size_t prevstart = ls->pos - prevlen;
                if (prevlen > sizeof(tmp) || currlen > sizeof(tmp)) break;
                if (linenoiseRangeOverlapsFold(ls,prevstart,prevlen+currlen)) {
                    linenoiseBeep(ls);
                    break;
                }
                /* Copy current char to tmp, move previous char right, paste tmp. */
                memcpy(tmp, ls->buf + ls->pos, currlen);
                memmove(ls->buf + prevstart + currlen, ls->buf + prevstart, prevlen);
                memcpy(ls->buf + prevstart, tmp, currlen);
                if (ls->pos + currlen <= ls->len) ls->pos += currlen;
                linenoiseRefreshLine(ls);
            }
        } break;
        case CTRL_B: {
            linenoiseEditMoveLeft(ls);
        } break;
        case CTRL_F: {
            linenoiseEditMoveRight(ls);
        } break;
        case CTRL_P: {
            linenoiseEditHistoryNext(ls, LINENOISE_HISTORY_PREV);
        } break;
        case CTRL_N: {
            linenoiseEditHistoryNext(ls, LINENOISE_HISTORY_NEXT);
        } break;
        case ESC: {
            /* ESC O sequences. */
            if (ls->command.buf[1] == 'O' && ls->command.pos == 3) {
                switch(ls->command.buf[2]) {
                    case 'H': /* Home */
                        linenoiseEditMoveHome(ls);
                        break;
                    case 'F': /* End*/
                        linenoiseEditMoveEnd(ls);
                        break;
                }
            }
        } break;
      case CSI: {
          char final = ls->command.buf[ls->command.pos-1];
          DEBUG(stderr, "CSI %s %d\n",
                &ls->command.buf[1], ls->command.pos);
          switch (final) {
             case 'A': { /* Up */
                 linenoiseEditHistoryNext(ls, LINENOISE_HISTORY_PREV);
             } break;
             case 'B': { /* Down */
                 linenoiseEditHistoryNext(ls, LINENOISE_HISTORY_NEXT);
             } break;
             case 'C': { /* Right */
                 linenoiseEditMoveRight(ls);
             } break;
             case 'D':{ /* Left */
                 linenoiseEditMoveLeft(ls);
             }break;
             case 'H': { /* Home */
                 linenoiseEditMoveHome(ls);
             } break;
             case 'F': { /* End*/
                 linenoiseEditMoveEnd(ls);
             } break;
             case 'R': { /* Cursor position */
                 int row;
                 int column;
                 if (sscanf((char *)ls->command.buf, "\x9b%d;%dR",
                            &row, &column) == 2) {
                     ls->cols = column + 1;
                 }
             } break;
             case '~': {
                 if (ls->command.pos == 3 && ls->command.buf[1] == '3') {
                     linenoiseEditDelete(ls);
                 } else if (ls->command.pos == 5 &&
                            memcmp(&ls->command.buf[1],"200",3) == 0) {
                     ls->bracketed_paste = 1;
                     ls->brack_start = ls->pos;
                 } else {
                     DEBUG(stderr, "Unknown CSI %*s\n",
                             ls->command.pos, &ls->command.buf[1]);
                 }
             } break;
             default: {
                 DEBUG(stderr, "Unknown CSI %*s\n",
                         ls->command.pos, &ls->command.buf[1]);
             } break;
          }
          if (ls->command.buf[1] >= '0' && ls->command.buf[1] <= '9') {
          }
      } break;
      case CTRL_U: {
          /* Ctrl+u, delete the whole line. */
          ls->buf[0] = '\0';
          ls->pos = ls->len = 0;
          linenoiseFoldClear(ls);
          linenoiseRefreshLine(ls);
      } break;
      case CTRL_K: {
          /* Ctrl+k, delete from current to end of line. */
          linenoiseAdjustFoldsAfterDelete(ls,ls->pos,ls->len-ls->pos);
          ls->buf[ls->pos] = '\0';
          ls->len = ls->pos;
          linenoiseRefreshLine(ls);
      } break;
      case CTRL_A: {
          /* Ctrl+a, go to the start of the line */
          linenoiseEditMoveHome(ls);
      } break;
      case CTRL_E: {
          /* ctrl+e, go to the end of the line */
          linenoiseEditMoveEnd(ls);
      } break;
      case CTRL_L: {
          /* ctrl+l, clear screen */
          linenoiseClearScreen(ls);
          linenoiseRefreshLine(ls);
      } break;
      case CTRL_W: {
          /* ctrl+w, delete previous word */
          linenoiseEditDeletePrevWord(ls);
      } break;
  }
out:
    return 0;
}

static void linenoiseEnter(struct linenoiseState *ls)
{
    /* Start editing a new line */
    struct linenoiseReaderWriter *rw = &ls->reader_writer;
    if (rw->enter) {
        rw->enter(rw->context, ls);
    }

    ls->in_completion = 0;
    ls->oldpos = 0;
    ls->pos = 0;
    ls->len = 0;
    linenoiseFoldClear(ls);

    ls->oldrows = 0;
    ls->oldrpos = 1;  /* Cursor starts on row 1. */
    ls->history_index = 0;

    /* Buffer starts empty. */
    ls->buf[0] = '\0';
    ls->buflen--; /* Make sure there is always space for the nulterm */

    /* The latest history entry is always our current buffer, that
     * initially is just an empty string. */
    linenoiseHistoryAdd("");

    //rw->writer(rw->context, (uint8_t*)"\x1b[999C", 6, NULL);
    //rw->writer(rw->context, (uint8_t*)"\x1b[6n", 4, NULL);
    //rw->writer(rw->context, (uint8_t*)"\x1b[999D", 6, NULL);
    linenoiseWrite(ls,
                   "\r"        /* Start of line */
                   "\x1b[s"    /* Save cursor */
                   "\x1b[999C" /* Move cursor to column 999 */
                   "\x1b[6n"   /* Send cursor position */
                   "\x1b[u", /* restore cursor */
                   17);
        linenoiseWrite(ls, ls->prompt, ls->plen);
}

static void linenoiseLeave(struct linenoiseState *ls)
{
    struct linenoiseReaderWriter *rw = &ls->reader_writer;
    if (rw->leave) {
        rw->leave(rw->context, ls);
    }
    rw->writer(rw->context, (uint8_t *)"\n", 1, NULL);
}

const char *linenoiseEditUntil(struct linenoiseState *ls,
                               struct linenoiseCondition *condition)
{
    const char *result = NULL;
    struct linenoiseReaderWriter *rw = &ls->reader_writer;

    linenoiseEnter(ls);
    ls->state = IDLE;
    for (;;) {
        DEBUG(stderr, "\rSTATE %d\n", ls->state);
        if (IDLE <= ls->state && ls->state < WRITE_START) {
            uint8_t ch;
            if (ls->readahead) {
                ch = ls->readahead & 0xff;
                ls->readahead = 0;
            } else if (rw->reader(rw->context, &ch, 1, condition) <= 0) {
                /* No data before condition signalled true... */
                result = linenoiseEditMore;
                break;
            }
            consume_char(ls, ch);
            if (ls->state != READ_DONE) {
                /* more to read */
                continue;
            }
            if (ls->code_point.pos) {
                handle_code_point(ls);
            } else if (ls->command.pos) {
                handle_command(ls);
            } else {
                /* read done, but neither code point or command */
                break;
            }
            if (ls->state == RESULT) {
                result = ls->buf;
                break;
            } else if (ls->state == EXIT) {
                result = NULL;
                break;
            }
            ls->state = IDLE;
        }
    }
    linenoiseLeave(ls);
    return result;
}

const char *linenoiseEditMore = "If you see this, you are misusing the API: when linenoiseEditFeed() is called, if it returns linenoiseEditMore the user is yet editing the line. See the README file for more information.";

