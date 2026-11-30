/** \file   monitor_network.c
 *  \brief  Monitor implementation - network access
 *
 *  \author Spiro Trikaliotis <spiro.trikaliotis@gmx.de>
 */

/*
 * This file is part of VICE, the Versatile Commodore Emulator.
 * See README for copyright notice.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA
 *  02111-1307  USA.
 *
 */

#include "vice.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#include "cmdline.h"
#include "lib.h"
#include "log.h"
#include "monitor.h"
#include "monitor_network.h"
#include "montypes.h"
#include "resources.h"
#include "ui.h"
#include "uiapi.h"
#include "util.h"
#include "vicesocket.h"

#ifdef HAVE_NETWORK

#define ADDR_LIMIT(x) ((uint16_t)(addr_mask(x)))

static vice_network_socket_t * listen_socket = NULL;
static vice_network_socket_t * connected_socket = NULL;

static char * monitor_server_address = NULL;
static int monitor_enabled = 0;

/* Received bytes not handled yet: text to be split into command lines (line
   mode), or key presses for the screen editor. It is kept between calls, so a
   line that arrives in pieces (one key at a time) is not lost. */
static char cmd_buffer[260] = { 0 };
static int cmd_bufferpos = 0;

/* Telnet clients (PuTTY in telnet mode, telnet.exe) send option negotiation
   (IAC sequences) and expect CR LF line ends. A connection is treated as telnet
   once it sends an IAC byte; plain clients (netcat, scripts) never do, so for
   them the output stays exactly as before.

   A telnet client is offered character mode (we echo, no go-ahead) and asked
   for its window size. If it agrees to all of that, the monitor runs a C64
   style screen editor for it (see below); otherwise the client keeps its own
   line editing and local echo, as before. */
#define TELNET_SE    240
#define TELNET_SB    250
#define TELNET_WILL  251
#define TELNET_WONT  252
#define TELNET_DO    253
#define TELNET_DONT  254
#define TELNET_IAC   255

#define TELOPT_ECHO  1
#define TELOPT_SGA   3
#define TELOPT_NAWS  31

enum telnet_state_e {
    TELNET_STATE_DATA,
    TELNET_STATE_IAC,
    TELNET_STATE_OPTION,
    TELNET_STATE_SB,
    TELNET_STATE_SB_IAC
};

/* state of a telnet option we support */
enum telnet_opt_e {
    TELNET_OPT_NO,
    TELNET_OPT_ASKED,       /* we asked, no answer yet */
    TELNET_OPT_YES
};

static int telnet_client = 0;           /* client has sent telnet commands */
static enum telnet_state_e telnet_state = TELNET_STATE_DATA;
static unsigned char telnet_option_cmd = 0;
static enum telnet_opt_e telnet_us_echo;    /* we echo the client's keys */
static enum telnet_opt_e telnet_us_sga;     /* we send no go-aheads */
static enum telnet_opt_e telnet_him_sga;    /* client sends no go-aheads */
static enum telnet_opt_e telnet_him_naws;   /* client tells its window size */
static unsigned char telnet_sb[16];         /* subnegotiation being received */
static int telnet_sb_len = 0;
static int naws_cols = 0;                   /* client window size, 0 = unknown */
static int naws_rows = 0;
static int input_last_cr = 0;           /* last received data byte was CR */
static int output_last_cr = 0;          /* last sent byte was CR */

/* ------------------------------------------------------------------------- */

/* Screen editor for telnet clients in character mode (PuTTY).

   The monitor keeps its own copy of the client's screen: every byte sent to
   the client goes through scr_put() and friends, which update the copy, and
   the cursor is placed with absolute moves (ESC [ row ; col H). The model
   follows xterm/PuTTY: a character written in the last column leaves the
   cursor there with a pending wrap, the next character wraps.

   At the prompt, keys edit the command line (insert mode, history on Page
   Up/Down or Ctrl+P/N). Up leaves the prompt: then the arrow keys move over
   the visible screen, typing overwrites, Backspace rubs out, Delete/Insert
   move the rest of the row, and Enter sends the row under the cursor (a
   prompt at its start is dropped) as if it was typed at the prompt. Same
   keys as the GTK3 monitor window. */

#define SCR_MAX_COLS    256
#define SCR_MAX_ROWS    160
#define ED_MAX_LINE     250
#define ED_HISTORY      64

enum {
    KEY_UP = 0x100,
    KEY_DOWN,
    KEY_RIGHT,
    KEY_LEFT,
    KEY_HOME,
    KEY_END,
    KEY_INSERT,
    KEY_DELETE,
    KEY_PGUP,
    KEY_PGDN
};

static int screen_editor_enabled = 1;   /* resource MonitorScreenEditor */
static int char_mode = 0;               /* screen editor is on */
static unsigned char scr[SCR_MAX_ROWS][SCR_MAX_COLS];
static int scr_cols = 80;
static int scr_rows = 24;
static int scr_row = 0;                 /* client's cursor */
static int scr_col = 0;
static int scr_wrap = 0;                /* cursor in the last column, wrap pending */
static unsigned char scr_out[1024];     /* bytes for the client, not sent yet */
static size_t scr_out_len = 0;
static int scr_send_failed = 0;

static int prompt_waiting = 0;          /* a prompt is shown, no line returned yet */
static char *ed_prompt = NULL;          /* text of the last prompt */
static int ed_active = 0;               /* the line editor waits for a line */
static int ed_screen = 0;               /* cursor is away from the prompt */
static int ed_row = 0;                  /* where the command line starts */
static int ed_col = 0;
static char ed_line[ED_MAX_LINE + 1];
static int ed_len = 0;
static int ed_pos = 0;

static char *ed_history[ED_HISTORY];
static int ed_history_count = 0;
static int ed_history_pos = 0;

static int key_state = 0;               /* 0 = data, 1 = ESC, 2 = CSI, 3 = SS3 */
static int key_param = 0;               /* first CSI parameter */
static int key_param_index = 0;

static void scr_flush(void)
{
    if (scr_out_len > 0 && connected_socket != NULL) {
        if ((size_t)vice_network_send(connected_socket, scr_out, scr_out_len, 0) != scr_out_len) {
            scr_send_failed = 1;
        }
    }
    scr_out_len = 0;
}

static void scr_raw(const char *s, size_t len)
{
    while (len-- > 0) {
        if (scr_out_len == sizeof scr_out) {
            scr_flush();
        }
        scr_out[scr_out_len++] = (unsigned char)*s++;
    }
}

static void scr_raw_str(const char *s)
{
    scr_raw(s, strlen(s));
}

static void scr_clear_model(void)
{
    memset(scr, ' ', sizeof scr);
    scr_row = 0;
    scr_col = 0;
    scr_wrap = 0;
}

static void scr_goto(int row, int col)
{
    char seq[32];

    if (row < 0) {
        row = 0;
    } else if (row >= scr_rows) {
        row = scr_rows - 1;
    }
    if (col < 0) {
        col = 0;
    } else if (col >= scr_cols) {
        col = scr_cols - 1;
    }
    if (row == scr_row && col == scr_col && !scr_wrap) {
        return;     /* already there */
    }
    snprintf(seq, sizeof seq, "\033[%d;%dH", row + 1, col + 1);
    scr_raw_str(seq);
    scr_row = row;
    scr_col = col;
    scr_wrap = 0;
}

/* the client's screen scrolled up one row */
static void scr_scroll(void)
{
    memmove(scr[0], scr[1], (size_t)(scr_rows - 1) * SCR_MAX_COLS);
    memset(scr[scr_rows - 1], ' ', SCR_MAX_COLS);
    ed_row--;
}

static void scr_newline(void)
{
    scr_raw("\r\n", 2);
    scr_col = 0;
    scr_wrap = 0;
    if (scr_row >= scr_rows - 1) {
        scr_scroll();
    } else {
        scr_row++;
    }
}

/* one character at the cursor; anything but printable ASCII is shown as '.'
   (bytes above 0x7f would not take exactly one cell on a UTF-8 terminal) */
static void scr_put(int c)
{
    char ch;

    if (c < 0x20 || c > 0x7e) {
        c = '.';
    }
    if (scr_wrap) {
        scr_col = 0;
        scr_wrap = 0;
        if (scr_row >= scr_rows - 1) {
            scr_scroll();
        } else {
            scr_row++;
        }
    }
    scr[scr_row][scr_col] = (unsigned char)c;
    ch = (char)c;
    scr_raw(&ch, 1);
    if (scr_col >= scr_cols - 1) {
        scr_wrap = 1;
    } else {
        scr_col++;
    }
}

/* monitor output */
static void scr_output(const char *buffer, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)buffer[i];

        switch (c) {
            case '\n':
                scr_newline();
                break;
            case '\r':
                scr_raw("\r", 1);
                scr_col = 0;
                scr_wrap = 0;
                break;
            case '\t':
                do {
                    scr_put(' ');
                } while (!scr_wrap && (scr_col % 8) != 0);
                break;
            case '\a':
                scr_raw("\a", 1);
                break;
            case '\b':
                scr_goto(scr_row, scr_wrap ? scr_col : scr_col - 1);
                break;
            case 0:
                break;
            default:
                scr_put(c);
                break;
        }
    }
}

/* draw the screen copy again (after a resize or Ctrl+L); the caller places
   the cursor */
static void scr_repaint(void)
{
    int r;
    int n;

    scr_raw_str("\033[H\033[2J");
    for (r = 0; r < scr_rows; r++) {
        n = scr_cols;
        while (n > 0 && scr[r][n - 1] == ' ') {
            n--;
        }
        if (n > 0) {
            scr_goto(r, 0);
            scr_raw((const char *)scr[r], (size_t)n);
        }
    }
    scr_goto(0, 0);
}

/* screen position of command line position pos */
static void ed_where(int pos, int *row, int *col)
{
    int off = ed_col + pos;

    *row = ed_row + off / scr_cols;
    *col = off % scr_cols;
}

/* cursor to command line position pos, scrolling if that is below the
   screen */
static void ed_goto(int pos)
{
    int r;
    int c;

    ed_where(pos, &r, &c);
    while (r >= scr_rows) {
        scr_goto(scr_rows - 1, 0);
        scr_newline();          /* scrolls; ed_row moves up */
        ed_where(pos, &r, &c);
    }
    scr_goto(r, c);
}

/* draw the command line from position from; old_len is its length on the
   screen before the change (the rest is blanked) */
static void ed_redraw(int from, int old_len)
{
    int i;

    ed_goto(from);
    for (i = from; i < ed_len; i++) {
        scr_put((unsigned char)ed_line[i]);
    }
    for (; i < old_len; i++) {
        scr_put(' ');
    }
    ed_goto(ed_pos);
}

static void ed_set_line(const char *text)
{
    int old_len = ed_len;

    strncpy(ed_line, text, ED_MAX_LINE);
    ed_line[ED_MAX_LINE] = 0;
    ed_len = (int)strlen(ed_line);
    ed_pos = ed_len;
    ed_redraw(0, old_len);
}

/* a prompt was just sent: the command line starts at the cursor */
static void ed_start(void)
{
    ed_active = 1;
    ed_screen = 0;
    ed_row = scr_row;
    ed_col = scr_col + scr_wrap;    /* pending wrap: the next row */
    ed_len = 0;
    ed_pos = 0;
    ed_line[0] = 0;
    ed_history_pos = ed_history_count;
}

static void ed_leave_screen(void)
{
    if (ed_screen) {
        ed_screen = 0;
        ed_goto(ed_pos);
    }
}

static void ed_history_add(const char *line)
{
    if (line[0] == 0
        || (ed_history_count > 0 && strcmp(ed_history[ed_history_count - 1], line) == 0)) {
        return;
    }
    if (ed_history_count == ED_HISTORY) {
        lib_free(ed_history[0]);
        memmove(ed_history, ed_history + 1, (ED_HISTORY - 1) * sizeof ed_history[0]);
        ed_history_count--;
    }
    ed_history[ed_history_count++] = lib_strdup(line);
}

static void ed_history_move(int step)
{
    int pos = ed_history_pos + step;

    if (pos < 0 || pos > ed_history_count) {
        return;
    }
    ed_history_pos = pos;
    ed_set_line(pos == ed_history_count ? "" : ed_history[pos]);
}

/* Enter: the command line is done, the cursor goes to the next row */
static char *ed_submit(void)
{
    ed_screen = 0;
    ed_line[ed_len] = 0;
    if (ed_len > 0) {
        /* rewrite the last character: a line that ends in the last column
           then leaves a pending wrap, like the client has it */
        ed_goto(ed_len - 1);
        scr_put((unsigned char)ed_line[ed_len - 1]);
    } else {
        ed_goto(0);
    }
    scr_newline();
    ed_history_add(ed_line);
    ed_active = 0;
    return lib_strdup(ed_line);
}

/* Enter away from the prompt: the row under the cursor becomes the command
   line. A monitor prompt at its start ("(C:$e5cf) ") is dropped; the monitor
   itself drops the text column of `m` lines. */
static char *ed_send_screen_row(void)
{
    char text[SCR_MAX_COLS + 1];
    char *start;
    char *p;
    int n = scr_cols;

    while (n > 0 && scr[scr_row][n - 1] == ' ') {
        n--;
    }
    memcpy(text, scr[scr_row], (size_t)n);
    text[n] = 0;

    start = text;
    if (start[0] == '(') {
        p = strstr(start, ") ");
        if (p != NULL && p - start <= 12 && strchr(start, '$') != NULL
                && strchr(start, '$') < p) {
            start = p + 2;
        }
    }

    ed_screen = 0;
    ed_set_line(start);
    return ed_submit();
}

/* a key at the prompt (command line editing) */
static char *ed_key_line(int key)
{
    int r;
    int c;
    int old_len = ed_len;

    switch (key) {
        case '\r':
        case '\n':
            return ed_submit();
        case KEY_UP:
            /* leave the prompt: screen editing */
            ed_where(ed_pos, &r, &c);
            if (r > 0) {
                scr_goto(r - 1, c);
                ed_screen = 1;
            }
            break;
        case KEY_LEFT:
        case 2:     /* Ctrl+B */
            if (ed_pos > 0) {
                ed_goto(--ed_pos);
            }
            break;
        case KEY_RIGHT:
        case 6:     /* Ctrl+F */
            if (ed_pos < ed_len) {
                ed_goto(++ed_pos);
            }
            break;
        case KEY_HOME:
        case 1:     /* Ctrl+A */
            ed_pos = 0;
            ed_goto(ed_pos);
            break;
        case KEY_END:
        case 5:     /* Ctrl+E */
            ed_pos = ed_len;
            ed_goto(ed_pos);
            break;
        case 0x7f:  /* Backspace */
        case '\b':
            if (ed_pos > 0) {
                memmove(ed_line + ed_pos - 1, ed_line + ed_pos, (size_t)(ed_len - ed_pos));
                ed_len--;
                ed_pos--;
                ed_redraw(ed_pos, old_len);
            }
            break;
        case KEY_DELETE:
        case 4:     /* Ctrl+D */
            if (ed_pos < ed_len) {
                memmove(ed_line + ed_pos, ed_line + ed_pos + 1, (size_t)(ed_len - ed_pos - 1));
                ed_len--;
                ed_redraw(ed_pos, old_len);
            }
            break;
        case 0x15:  /* Ctrl+U: delete up to the cursor */
            memmove(ed_line, ed_line + ed_pos, (size_t)(ed_len - ed_pos));
            ed_len -= ed_pos;
            ed_pos = 0;
            ed_redraw(0, old_len);
            break;
        case 0x0b:  /* Ctrl+K: delete to the end */
            ed_len = ed_pos;
            ed_redraw(ed_pos, old_len);
            break;
        case KEY_PGUP:
        case 0x10:  /* Ctrl+P */
            ed_history_move(-1);
            break;
        case KEY_PGDN:
        case 0x0e:  /* Ctrl+N */
            ed_history_move(1);
            break;
        case 0x0c:  /* Ctrl+L */
            scr_repaint();
            ed_goto(ed_pos);
            break;
        default:
            if (key >= 0x20 && key <= 0x7e && ed_len < ED_MAX_LINE) {
                memmove(ed_line + ed_pos + 1, ed_line + ed_pos, (size_t)(ed_len - ed_pos));
                ed_line[ed_pos] = (char)key;
                ed_len++;
                ed_pos++;
                ed_redraw(ed_pos - 1, old_len);
            }
            break;
    }
    return NULL;
}

/* a key while the cursor is away from the prompt (screen editing) */
static char *ed_key_screen(int key)
{
    int n;

    switch (key) {
        case KEY_UP:
            if (scr_row > 0) {
                scr_goto(scr_row - 1, scr_col);
            }
            break;
        case KEY_DOWN:
            if (scr_row + 1 >= ed_row) {
                ed_leave_screen();      /* back on the prompt */
            } else {
                scr_goto(scr_row + 1, scr_col);
            }
            break;
        case KEY_LEFT:
            scr_goto(scr_row, scr_col - 1);
            break;
        case KEY_RIGHT:
            scr_goto(scr_row, scr_col + 1);
            break;
        case KEY_HOME:
            scr_goto(scr_row, 0);
            break;
        case KEY_END:
            n = scr_cols;
            while (n > 0 && scr[scr_row][n - 1] == ' ') {
                n--;
            }
            scr_goto(scr_row, n);
            break;
        case 0x7f:  /* Backspace: rub out left of the cursor */
        case '\b':
            if (scr_col > 0) {
                n = scr_col - 1;
                scr_goto(scr_row, n);
                scr_put(' ');
                scr_goto(scr_row, n);
            }
            break;
        case KEY_DELETE:    /* the rest of the row moves left */
            memmove(&scr[scr_row][scr_col], &scr[scr_row][scr_col + 1],
                    (size_t)(scr_cols - scr_col - 1));
            scr[scr_row][scr_cols - 1] = ' ';
            scr_raw_str("\033[P");
            break;
        case KEY_INSERT:    /* the rest of the row moves right */
            memmove(&scr[scr_row][scr_col + 1], &scr[scr_row][scr_col],
                    (size_t)(scr_cols - scr_col - 1));
            scr[scr_row][scr_col] = ' ';
            scr_raw_str("\033[@");
            break;
        case '\r':
        case '\n':
            return ed_send_screen_row();
        case 0x0c:  /* Ctrl+L */
            n = scr_col;
            key = scr_row;
            scr_repaint();
            scr_goto(key, n);
            break;
        default:
            if (key >= 0x20 && key <= 0x7e) {
                scr_put(key);           /* overwrite */
                if (scr_wrap) {
                    scr_goto(scr_row, scr_col);
                }
                break;
            }
            /* other keys (history, Ctrl+U, ...) work on the command line */
            ed_leave_screen();
            return ed_key_line(key);
    }
    return NULL;
}

static char *ed_key(int key)
{
    return ed_screen ? ed_key_screen(key) : ed_key_line(key);
}

static char *ed_csi_key(int final, int param)
{
    switch (final) {
        case 'A': return ed_key(KEY_UP);
        case 'B': return ed_key(KEY_DOWN);
        case 'C': return ed_key(KEY_RIGHT);
        case 'D': return ed_key(KEY_LEFT);
        case 'H': return ed_key(KEY_HOME);
        case 'F': return ed_key(KEY_END);
        case '~':
            switch (param) {
                case 1:
                case 7: return ed_key(KEY_HOME);
                case 2: return ed_key(KEY_INSERT);
                case 3: return ed_key(KEY_DELETE);
                case 4:
                case 8: return ed_key(KEY_END);
                case 5: return ed_key(KEY_PGUP);
                case 6: return ed_key(KEY_PGDN);
                default: break;
            }
            break;
        default:
            break;
    }
    return NULL;
}

/* one received byte; the escape sequence state is kept between packets */
static char *ed_input_byte(unsigned char c)
{
    switch (key_state) {
        case 1:     /* after ESC */
            key_state = 0;
            if (c == '[') {
                key_state = 2;
                key_param = 0;
                key_param_index = 0;
                return NULL;
            }
            if (c == 'O') {
                key_state = 3;
                return NULL;
            }
            break;  /* a lone Escape is ignored */
        case 2:     /* CSI: parameters up to the final byte */
            if (c >= '0' && c <= '9') {
                if (key_param_index == 0 && key_param < 1000) {
                    key_param = key_param * 10 + (c - '0');
                }
                return NULL;
            }
            if (c >= 0x20 && c <= 0x3f) {
                if (c == ';') {
                    key_param_index++;
                }
                return NULL;
            }
            key_state = 0;
            if (c >= 0x40 && c <= 0x7e) {
                return ed_csi_key(c, key_param);
            }
            break;
        case 3:     /* SS3 */
            key_state = 0;
            return ed_csi_key(c, 0);
        default:
            break;
    }
    if (c == 0x1b) {
        key_state = 1;
        return NULL;
    }
    return ed_key(c);
}

/* Handle received keys until a command line is done. Keys after it stay in
   cmd_buffer for the next prompt. */
static char *ed_process(void)
{
    int i = 0;
    char *line = NULL;

    if (!ed_active) {
        return NULL;    /* keys wait for the prompt */
    }
    while (i < cmd_bufferpos && line == NULL) {
        line = ed_input_byte((unsigned char)cmd_buffer[i++]);
    }
    memmove(cmd_buffer, cmd_buffer + i, (size_t)(cmd_bufferpos - i));
    cmd_bufferpos -= i;
    cmd_buffer[cmd_bufferpos] = 0;
    scr_flush();
    return line;
}

/* the client changed its window size: keep the prompt row on the screen and
   draw everything again */
static void scr_resize(int cols, int rows)
{
    int shift;
    int r;
    int c;
    int pos;
    int keep;

    /* the command line is drawn again in the new width */
    if (ed_active) {
        for (pos = 0; pos < ed_len; pos++) {
            ed_where(pos, &r, &c);
            if (r >= 0 && r < scr_rows) {
                scr[r][c] = ' ';
            }
        }
    }

    keep = ed_active ? ed_row : scr_row;
    shift = keep - (rows - 1);
    if (shift > 0) {
        memmove(scr[0], scr[shift], (size_t)(scr_rows - shift) * SCR_MAX_COLS);
        memset(scr[scr_rows - shift], ' ', (size_t)shift * SCR_MAX_COLS);
        ed_row -= shift;
        scr_row -= shift;
    }
    for (r = 0; r < SCR_MAX_ROWS; r++) {
        if (r >= scr_rows || r >= rows) {
            memset(scr[r], ' ', SCR_MAX_COLS);
        } else if (cols < scr_cols) {
            memset(scr[r] + cols, ' ', (size_t)(SCR_MAX_COLS - cols));
        }
    }
    scr_cols = cols;
    scr_rows = rows;
    if (ed_col >= scr_cols) {
        ed_col = scr_cols - 1;
    }
    if (ed_row < 0) {
        ed_row = 0;
    }

    scr_repaint();
    if (ed_active) {
        ed_screen = 0;
        ed_redraw(0, 0);
    } else {
        scr_goto(scr_row, scr_col);
    }
}

/* turn the screen editor on or off after a telnet option or window size
   change */
static void scr_check_mode(void)
{
    int want = telnet_us_echo == TELNET_OPT_YES && telnet_us_sga == TELNET_OPT_YES
               && naws_cols > 0;

    if (want && !char_mode) {
        char_mode = 1;
        scr_cols = naws_cols;
        scr_rows = naws_rows;
        scr_clear_model();
        key_state = 0;
        scr_raw_str("\033[H\033[2J");
        if (prompt_waiting && ed_prompt != NULL) {
            /* the prompt was sent before: show it again */
            scr_output(ed_prompt, strlen(ed_prompt));
            ed_start();
        }
        scr_flush();
    } else if (!want && char_mode) {
        char_mode = 0;
        ed_active = 0;
        ed_screen = 0;
    } else if (char_mode && (naws_cols != scr_cols || naws_rows != scr_rows)) {
        scr_resize(naws_cols, naws_rows);
        scr_flush();
    }
}

/* ------------------------------------------------------------------------- */

static void monitor_network_telnet_send(unsigned char cmd, unsigned char option);
static void monitor_network_telnet_offer(void);

/* Setting changed (resource MonitorScreenEditor). A connected telnet client is
   switched right away: off = we stop echoing (it edits lines itself again),
   on = character mode is offered again. */
void monitor_network_set_screen_editor(int enabled)
{
    if (enabled == screen_editor_enabled) {
        return;
    }
    if (!enabled && connected_socket != NULL && telnet_client) {
        if (telnet_us_echo != TELNET_OPT_NO) {
            monitor_network_telnet_send(TELNET_WONT, TELOPT_ECHO);
        }
        if (telnet_us_sga != TELNET_OPT_NO) {
            monitor_network_telnet_send(TELNET_WONT, TELOPT_SGA);
        }
    }
    screen_editor_enabled = enabled;
    if (connected_socket == NULL || !telnet_client) {
        return;
    }
    if (enabled) {
        int naws = telnet_him_naws;

        monitor_network_telnet_offer();
        if (naws == TELNET_OPT_YES) {
            telnet_him_naws = TELNET_OPT_YES;   /* size known, DO NAWS is a no-op */
        }
    } else {
        telnet_us_echo = TELNET_OPT_NO;
        telnet_us_sga = TELNET_OPT_NO;
        scr_check_mode();
        if (prompt_waiting && ed_prompt != NULL) {
            /* the client edits lines itself again: a fresh prompt for it */
            monitor_network_transmit("\n", 1);
            monitor_network_transmit(ed_prompt, strlen(ed_prompt));
        }
    }
}

/* forget everything about the previous connection */
static void monitor_network_reset_connection_state(void)
{
    cmd_bufferpos = 0;
    cmd_buffer[0] = 0;
    telnet_client = 0;
    telnet_state = TELNET_STATE_DATA;
    telnet_option_cmd = 0;
    telnet_us_echo = TELNET_OPT_NO;
    telnet_us_sga = TELNET_OPT_NO;
    telnet_him_sga = TELNET_OPT_NO;
    telnet_him_naws = TELNET_OPT_NO;
    telnet_sb_len = 0;
    naws_cols = 0;
    naws_rows = 0;
    input_last_cr = 0;
    output_last_cr = 0;
    char_mode = 0;
    scr_out_len = 0;
    scr_send_failed = 0;
    prompt_waiting = 0;
    ed_active = 0;
    ed_screen = 0;
    key_state = 0;
}

int monitor_network_transmit(const char * buffer, size_t buffer_length)
{
    int error = 0;

    if (connected_socket && char_mode) {
        if (ed_active) {
            /* output while a line is edited: after the line */
            ed_screen = 0;
            ed_goto(ed_len);
        }
        scr_output(buffer, buffer_length);
        scr_flush();
        error = scr_send_failed ? -1 : (int)buffer_length;
    } else if (connected_socket && !telnet_client) {
        size_t len = (size_t)vice_network_send(connected_socket, buffer, buffer_length, 0);

        if (len != buffer_length) {
            error = -1;
        } else {
            error = (int)len;
        }
    } else if (connected_socket) {
        /* telnet: LF -> CR LF, and a 0xff data byte is sent twice */
        unsigned char out[512];
        size_t outpos = 0;
        size_t i;

        for (i = 0; i < buffer_length; i++) {
            unsigned char c = (unsigned char)buffer[i];

            if (c == '\n' && !output_last_cr) {
                out[outpos++] = '\r';
            }
            if (c == TELNET_IAC) {
                out[outpos++] = TELNET_IAC;
            }
            out[outpos++] = c;
            output_last_cr = (c == '\r');

            if (outpos >= sizeof out - 3 || i == buffer_length - 1) {
                if ((size_t)vice_network_send(connected_socket, out, outpos, 0) != outpos) {
                    return -1;
                }
                outpos = 0;
            }
        }
        error = (int)buffer_length;
    }

    return error;
}

/* the monitor prompt; in the screen editor the command line starts after it */
int monitor_network_transmit_prompt(const char *prompt)
{
    int rc;

    util_string_set(&ed_prompt, prompt);
    prompt_waiting = 1;
    rc = monitor_network_transmit(prompt, strlen(prompt));
    if (connected_socket && char_mode) {
        ed_start();
    }
    return rc;
}

static void monitor_network_quit(void)
{
    vice_network_socket_close(connected_socket);
    connected_socket = NULL;
    monitor_network_reset_connection_state();
}

static void monitor_network_telnet_send(unsigned char cmd, unsigned char option)
{
    unsigned char msg[3];

    scr_flush();
    msg[0] = TELNET_IAC;
    msg[1] = cmd;
    msg[2] = option;
    vice_network_send(connected_socket, msg, sizeof msg, 0);
}

/* first telnet command from the client: offer character mode, ask for the
   window size */
static void monitor_network_telnet_offer(void)
{
    if (!screen_editor_enabled) {
        return;     /* line mode: every option is refused */
    }
    monitor_network_telnet_send(TELNET_WILL, TELOPT_ECHO);
    monitor_network_telnet_send(TELNET_WILL, TELOPT_SGA);
    monitor_network_telnet_send(TELNET_DO, TELOPT_SGA);
    monitor_network_telnet_send(TELNET_DO, TELOPT_NAWS);
    telnet_us_echo = TELNET_OPT_ASKED;
    telnet_us_sga = TELNET_OPT_ASKED;
    telnet_him_sga = TELNET_OPT_ASKED;
    telnet_him_naws = TELNET_OPT_ASKED;
}

static enum telnet_opt_e *monitor_network_telnet_us(unsigned char option)
{
    if (!screen_editor_enabled) {
        return NULL;
    }
    switch (option) {
        case TELOPT_ECHO: return &telnet_us_echo;
        case TELOPT_SGA: return &telnet_us_sga;
        default: return NULL;
    }
}

static enum telnet_opt_e *monitor_network_telnet_him(unsigned char option)
{
    if (!screen_editor_enabled) {
        return NULL;
    }
    switch (option) {
        case TELOPT_SGA: return &telnet_him_sga;
        case TELOPT_NAWS: return &telnet_him_naws;
        default: return NULL;
    }
}

/* WILL/WONT/DO/DONT from the client. An answer to our own request gets no
   reply (else both sides would keep answering each other); options we don't
   support are refused. */
static void monitor_network_telnet_option(unsigned char cmd, unsigned char option)
{
    enum telnet_opt_e *st;

    switch (cmd) {
        case TELNET_DO:
            st = monitor_network_telnet_us(option);
            if (st == NULL) {
                monitor_network_telnet_send(TELNET_WONT, option);
            } else {
                if (*st == TELNET_OPT_NO) {
                    monitor_network_telnet_send(TELNET_WILL, option);
                }
                *st = TELNET_OPT_YES;
            }
            break;
        case TELNET_DONT:
            st = monitor_network_telnet_us(option);
            if (st != NULL) {
                if (*st == TELNET_OPT_YES) {
                    monitor_network_telnet_send(TELNET_WONT, option);
                }
                *st = TELNET_OPT_NO;
            }
            break;
        case TELNET_WILL:
            st = monitor_network_telnet_him(option);
            if (st == NULL) {
                monitor_network_telnet_send(TELNET_DONT, option);
            } else {
                if (*st == TELNET_OPT_NO) {
                    monitor_network_telnet_send(TELNET_DO, option);
                }
                *st = TELNET_OPT_YES;
            }
            break;
        case TELNET_WONT:
            st = monitor_network_telnet_him(option);
            if (st != NULL) {
                if (*st == TELNET_OPT_YES) {
                    monitor_network_telnet_send(TELNET_DONT, option);
                }
                *st = TELNET_OPT_NO;
            }
            break;
        default:
            break;
    }
    scr_check_mode();
}

/* a complete subnegotiation (IAC SB ... IAC SE); only the window size */
static void monitor_network_telnet_subneg(void)
{
    if (telnet_sb_len >= 5 && telnet_sb[0] == TELOPT_NAWS) {
        int cols = (telnet_sb[1] << 8) | telnet_sb[2];
        int rows = (telnet_sb[3] << 8) | telnet_sb[4];

        if (cols == 0) {
            cols = 80;
        }
        if (rows == 0) {
            rows = 24;
        }
        naws_cols = cols < 20 ? 20 : (cols > SCR_MAX_COLS ? SCR_MAX_COLS : cols);
        naws_rows = rows < 4 ? 4 : (rows > SCR_MAX_ROWS ? SCR_MAX_ROWS : rows);
        scr_check_mode();
    }
}

/* Remove telnet commands from received bytes, in place, and answer them.
   Also drops NUL bytes (they would cut the line buffer short) and the LF or
   NUL that follows a CR, so CR LF is one line end (or one Enter key) even when
   it is split across two packets. Returns the new length. */
static size_t monitor_network_filter_input(unsigned char *buf, size_t len)
{
    size_t in;
    size_t out = 0;

    for (in = 0; in < len; in++) {
        unsigned char c = buf[in];

        switch (telnet_state) {
            case TELNET_STATE_DATA:
                if (c == TELNET_IAC) {
                    if (!telnet_client) {
                        telnet_client = 1;
                        monitor_network_telnet_offer();
                    }
                    telnet_state = TELNET_STATE_IAC;
                    continue;
                }
                if (input_last_cr && (c == '\n' || c == 0)) {
                    input_last_cr = 0;
                    continue;
                }
                input_last_cr = (c == '\r');
                if (c != 0) {
                    buf[out++] = c;
                }
                break;
            case TELNET_STATE_IAC:
                if (c == TELNET_IAC) {
                    /* escaped 0xff: not useful in a monitor command, drop it */
                    telnet_state = TELNET_STATE_DATA;
                } else if (c >= TELNET_WILL && c <= TELNET_DONT) {
                    telnet_option_cmd = c;
                    telnet_state = TELNET_STATE_OPTION;
                } else if (c == TELNET_SB) {
                    telnet_sb_len = 0;
                    telnet_state = TELNET_STATE_SB;
                } else {
                    /* NOP, IP, AYT, ...: ignored */
                    telnet_state = TELNET_STATE_DATA;
                }
                break;
            case TELNET_STATE_OPTION:
                telnet_state = TELNET_STATE_DATA;
                monitor_network_telnet_option(telnet_option_cmd, c);
                break;
            case TELNET_STATE_SB:
                if (c == TELNET_IAC) {
                    telnet_state = TELNET_STATE_SB_IAC;
                } else if (telnet_sb_len < (int)sizeof telnet_sb) {
                    telnet_sb[telnet_sb_len++] = c;
                }
                break;
            case TELNET_STATE_SB_IAC:
                if (c == TELNET_IAC) {
                    /* doubled 0xff inside the subnegotiation */
                    if (telnet_sb_len < (int)sizeof telnet_sb) {
                        telnet_sb[telnet_sb_len++] = c;
                    }
                    telnet_state = TELNET_STATE_SB;
                } else {
                    telnet_state = TELNET_STATE_DATA;
                    if (c == TELNET_SE) {
                        monitor_network_telnet_subneg();
                    }
                }
                break;
        }
    }

    return out;
}

ssize_t monitor_network_receive(char * buffer, size_t buffer_length)
{
    ssize_t count = 0;

    do {
        if (!connected_socket) {
            break;
        }

        count = vice_network_receive(connected_socket, buffer, buffer_length, 0);

        if (count < 0) {
            log_message(LOG_DEFAULT, "monitor_network_receive(): vice_network_receive() returned -1, breaking connection");
            monitor_network_quit();
        }
    } while (0);

    return count;
}

static int monitor_network_data_available(void)
{
    int available = 0;

    if (connected_socket != NULL) {
        available = vice_network_select_poll_one(connected_socket);
    } else if (listen_socket != NULL) {
        /* we have no connection yet, allow for connection */

        if (vice_network_select_poll_one(listen_socket)) {
            connected_socket = vice_network_accept(listen_socket);
            monitor_network_reset_connection_state();
        }
    }


    return available;
}

/* Read what the client sent into cmd_buffer, without telnet commands.
   Call only when data is available. Returns -1 when the connection was closed
   (and closes it), else the number of text bytes added (0 for a packet that
   held only telnet negotiation). */
static int monitor_network_fill_buffer(void)
{
    size_t space = sizeof cmd_buffer - 1 - (size_t)cmd_bufferpos;
    ssize_t n;
    size_t added;

    if (space == 0) {
        return 0;
    }

    n = monitor_network_receive(cmd_buffer + cmd_bufferpos, space);
    if (n <= 0) {
        monitor_network_quit();
        return -1;
    }

    added = monitor_network_filter_input((unsigned char *)cmd_buffer + cmd_bufferpos, (size_t)n);
    cmd_bufferpos += (int)added;
    cmd_buffer[cmd_bufferpos] = 0;

    return (int)added;
}

void monitor_check_remote(void)
{
    if (monitor_network_data_available()) {
        /* Read it now, so a telnet client is known before the monitor prints
           anything, and telnet negotiation alone does not stop the machine.
           In the screen editor any key stops the machine; the keys are
           handled after the prompt is shown. */
        if (monitor_network_fill_buffer() < 0) {
            return;
        }
        if (cmd_bufferpos > 0) {
            monitor_startup_trap();
        }
    }
}

int monitor_network_line_pending(void)
{
    if (connected_socket == NULL) {
        return 0;
    }
    if (char_mode) {
        /* keys typed after the last Enter, not handled yet */
        return ed_active && cmd_bufferpos > 0;
    }
    return strchr(cmd_buffer, '\n') != NULL
           || strchr(cmd_buffer, '\r') != NULL
           || cmd_bufferpos >= (int)sizeof cmd_buffer - 1;
}

static char * monitor_network_extract_text_command_line(char * pbuffer, int buffer_size, int * pbuffer_pos)
{
    char * cr_start = NULL;
    char * cr_end = NULL;
    char * p = NULL;

    do {
        cr_start = strchr(pbuffer, '\n');
        cr_end = strchr(pbuffer, '\r');

        if (cr_start || cr_end) {
            if (cr_start == NULL) {
                cr_start = cr_end;
            } else if (cr_end == NULL) {
                cr_end = cr_start;
            } else if (cr_end < cr_start) {
                char * cr_temp = cr_end;
                cr_end = cr_start;
                cr_start = cr_temp;
            }

            assert(cr_start != NULL);
            assert(cr_end != NULL);
        }

        if (cr_start) {
            assert(cr_end != NULL);

            *cr_start = 0;
            p = lib_strdup(pbuffer);

            memmove(pbuffer, cr_end + 1, strlen(cr_end + 1));

            *pbuffer_pos -= (int)(((long)strlen(p) + (cr_end - cr_start) + 1));
            pbuffer[*pbuffer_pos] = 0;
            break;
        } else if (*pbuffer_pos >= buffer_size) {
            /* we have a command that is too large:
             * process it anyway, so the sender knows something is wrong
             */
            p = lib_strdup(pbuffer);
            *pbuffer_pos = 0;
            pbuffer[0] = 0;
            break;
        }
    } while (0);

    return p;
}

/* the next command line from what was received, or NULL */
static char *monitor_network_next_line(void)
{
    if (char_mode) {
        return ed_process();
    }
    return monitor_network_extract_text_command_line(cmd_buffer, sizeof cmd_buffer - 1, &cmd_bufferpos);
}

/* Returns 0 when the connection was closed. Else 1, with *prompt set to the
   next command line, or to NULL when no complete line has arrived yet (the
   part received so far is kept for the next call). */
int monitor_network_get_command_line(char **prompt)
{
    /* commands already received (several lines in one packet) come first */
    *prompt = monitor_network_next_line();

    if (*prompt == NULL && monitor_network_data_available()) {
        if (monitor_network_fill_buffer() < 0) {
            *prompt = NULL;
            return 0;
        }
        *prompt = monitor_network_next_line();
    }

    if (*prompt != NULL) {
        prompt_waiting = 0;
    }
    return 1;
}

static int monitor_network_activate(void)
{
    vice_network_socket_address_t * server_addr = NULL;
    int error = 1;

    do {
        if (!monitor_server_address) {
            log_error(LOG_DEFAULT,
                "monitor_network_activate(): monitor server address not set");
            break;
        }

        server_addr = vice_network_address_generate(monitor_server_address, 0);
        if (!server_addr) {
            log_error(LOG_DEFAULT,
                "monitor_network_activate(): could not generate monitor server address?");
            break;
        }

        listen_socket = vice_network_server(server_addr);
        if (!listen_socket) {
            log_error(LOG_DEFAULT,
                "monitor_network_activate(): could not initialize listening socket");
            break;
        }

        error = 0;
    } while (0);

    if (server_addr) {
        vice_network_address_close(server_addr);
    }

    return error;
}

static int monitor_network_deactivate(void)
{
    if (listen_socket) {
        vice_network_socket_close(listen_socket);
        listen_socket = NULL;
    }

    return 0;
}

/* ------------------------------------------------------------------------- */

/*! \internal \brief set the network monitor to the enabled or disabled state

 \param val
   if 0, disable the network monitor; else, enable it.

 \param param
   unused

 \return
   0 on success. else -1.
*/
static int set_monitor_enabled(int value, void *param)
{
    int val = value ? 1 : 0;

    if (!val) {
        if (monitor_enabled) {
            if (monitor_network_deactivate() < 0) {
                return -1;
            }
        }
        monitor_enabled = 0;
        return 0;
    } else {
        if (!monitor_enabled) {
            if (monitor_network_activate() < 0) {
                return -1;
            }
        }

        monitor_enabled = 1;
        return 0;
    }
}

/*! \internal \brief set the network address of the network monitor

 \param name
   pointer to a buffer which holds the network server addresss.

 \param param
   unused

 \return
   0 on success, else -1.
*/
static int set_server_address(const char *name, void *param)
{
    if (monitor_server_address != NULL && name != NULL
        && strcmp(name, monitor_server_address) == 0) {
        return 0;
    }

    if (monitor_enabled) {
        monitor_network_deactivate();
    }
    util_string_set(&monitor_server_address, name);

    if (monitor_enabled) {
        monitor_network_activate();
    }

    return 0;
}

/*! \brief string resources used by the network monitor module */
static const resource_string_t resources_string[] = {
    { "MonitorServerAddress", "ip4://127.0.0.1:6510", RES_EVENT_NO, NULL,
      &monitor_server_address, set_server_address, NULL },
    RESOURCE_STRING_LIST_END
};

/*! \brief integer resources used by the network monitor module */
static const resource_int_t resources_int[] = {
    { "MonitorServer", 0, RES_EVENT_STRICT, (resource_value_t)0,
      &monitor_enabled, set_monitor_enabled, NULL },
    RESOURCE_INT_LIST_END
};

/*! \brief initialize the network monitor resources
 \return
   0 on success, else -1.

 \remark
   Registers the string and the integer resources
*/
int monitor_network_resources_init(void)
{
    if (resources_register_string(resources_string) < 0) {
        return -1;
    }

    return resources_register_int(resources_int);
}

/*! \brief uninitialize the network monitor resources */
void monitor_network_resources_shutdown(void)
{
    int i;

    monitor_network_deactivate();
    monitor_network_quit();

    lib_free(monitor_server_address);
    lib_free(ed_prompt);
    ed_prompt = NULL;
    for (i = 0; i < ed_history_count; i++) {
        lib_free(ed_history[i]);
    }
    ed_history_count = 0;
}

/* ------------------------------------------------------------------------- */

static const cmdline_option_t cmdline_options[] =
{
    { "-remotemonitor", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "MonitorServer", (resource_value_t)1,
      NULL, "Enable remote monitor" },
    { "+remotemonitor", SET_RESOURCE, CMDLINE_ATTRIB_NONE,
      NULL, NULL, "MonitorServer", (resource_value_t)0,
      NULL, "Disable remote monitor" },
    { "-remotemonitoraddress", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "MonitorServerAddress", NULL,
      "<Name>", "The local address the remote monitor should bind to" },
    CMDLINE_LIST_END
};

/*! \brief initialize the command-line options'
 \return
   0 on success, else -1.

 \remark
   Registers the command-line options
*/
int monitor_network_cmdline_options_init(void)
{
    return cmdline_register_options(cmdline_options);
}

vice_network_socket_t *monitor_get_connected_socket(void) {
    return connected_socket;
}

int monitor_is_remote(void)
{
    return connected_socket != NULL;
}

ui_jam_action_t monitor_network_ui_jam_dialog(const char *format, ...)
{
    char * txt;

    char init_string[] = "An error occurred: ";
    char end_string[] = "\n";

    va_list ap;
    va_start(ap, format);
    txt = lib_mvsprintf(format, ap);
    va_end(ap);

    monitor_network_transmit(init_string, sizeof init_string - 1);
    monitor_network_transmit(txt, strlen(txt));
    monitor_network_transmit(end_string, sizeof end_string - 1);

    lib_free(txt);

    return UI_JAM_MONITOR;
}

#else

int monitor_network_resources_init(void)
{
    return 0;
}

void monitor_network_resources_shutdown(void)
{
}

int monitor_network_cmdline_options_init(void)
{
    return 0;
}

void monitor_check_remote(void)
{
}

int monitor_network_transmit(const char * buffer, size_t buffer_length)
{
    return 0;
}

int monitor_network_transmit_prompt(const char *prompt)
{
    return 0;
}

void monitor_network_set_screen_editor(int enabled)
{
}

int monitor_network_get_command_line(char **prompt)
{
    return 0;
}

int monitor_network_line_pending(void)
{
    return 0;
}

int monitor_is_remote(void)
{
    return 0;
}

ui_jam_action_t monitor_network_ui_jam_dialog(const char *format, ...)
{
    return UI_JAM_HARD_RESET;
}

#endif
