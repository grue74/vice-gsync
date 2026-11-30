/** \file   ffmpegexedrv.c
 * \brie    Movie driver using FFMPEG executable
 *
 * \author  Andreas Matthies <andreas.matthies@gmx.net>
 * \author  groepaz@gmx.net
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

/*
    This is a video output driver implemented to replace the original FFMPEG
    driver. Instead of linking in the libraries, this one calls the ffmpeg
    executable and pipes the data to it.

    Video and audio go to ffmpeg's stdin as ONE stream: a live Matroska
    stream (unknown sizes) with a raw RGB24 video track and a 16-bit PCM audio
    track. Every block carries its exact time stamp: video frame n is at
    n * cycles_per_frame / cycles_per_second, audio sample n at n / rate.

    Earlier versions sent video and audio through two TCP sockets that ffmpeg
    listened on, written one after the other by the emulation thread. That
    deadlocked whenever ffmpeg waited for one input while VICE was blocked
    writing the other one (ffmpeg probes and opens its inputs one by one, and
    throttles an input that runs ahead). Small Windows socket buffers made it
    happen at once there. The two streams were also kept in step by dropping
    or doubling video frames, and the audio was primed with 4 seconds of
    silence that ffmpeg cut off again with "-ss 4".

    * https://ffmpeg.org/ffmpeg.html
    * https://www.matroska.org/technical/elements.html
 */

/* #define DEBUG_FFMPEG */

#include "vice.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>
#include <errno.h>

#ifdef WINDOWS_COMPILE
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#include <fcntl.h>
#endif

#include "archdep.h"
#include "archdep_file_exists.h"
#include "archdep_program_path.h"
#include "cmdline.h"
#include "coproc.h"
#include "ffmpegexedrv.h"
#include "gfxoutput.h"
#include "lib.h"
#include "log.h"
#include "machine.h"
#include "palette.h"
#include "resources.h"
#include "screenshot.h"
#include "sound.h"
#include "soundmovie.h"
#include "uiapi.h"
#include "util.h"

#ifdef DEBUG_FFMPEG
#define DBG(x) log_printf  x
#else
#define DBG(x)
#endif

#define AV_CODEC_ID_NONE      0
#define AV_CODEC_ID_MP2             1
#define AV_CODEC_ID_MP3             2
#define AV_CODEC_ID_FLAC            3
#define AV_CODEC_ID_PCM_S16LE       4
#define AV_CODEC_ID_AAC             5
#define AV_CODEC_ID_AC3             6
#define AV_CODEC_ID_MPEG4           7
#define AV_CODEC_ID_MPEG1VIDEO      8
#define AV_CODEC_ID_FFV1            9
#define AV_CODEC_ID_H264            10
#define AV_CODEC_ID_THEORA          11
#define AV_CODEC_ID_H265            12

/* ffmpeg codec names (each selects ffmpeg's default encoder for it) */
static const char *av_codec_get_option(int id)
{
    switch(id) {
        case AV_CODEC_ID_NONE: return "none";
        case AV_CODEC_ID_MP2: return "mp2";
        case AV_CODEC_ID_MP3: return "mp3";
        case AV_CODEC_ID_FLAC: return "flac";
        case AV_CODEC_ID_PCM_S16LE: return "pcm_s16le";   /* "s16le" is a format, not a codec */
        case AV_CODEC_ID_AAC: return "aac";
        case AV_CODEC_ID_AC3: return "ac3";
        case AV_CODEC_ID_MPEG4: return "mpeg4";
        case AV_CODEC_ID_MPEG1VIDEO: return "mpeg1video";
        case AV_CODEC_ID_FFV1: return "ffv1";
        case AV_CODEC_ID_H264: return "h264";
        case AV_CODEC_ID_THEORA: return "theora";
        case AV_CODEC_ID_H265: return "hevc";             /* ffmpeg has no codec called "h265" */
        default: return "unknown";
    }
}

/******************************************************************************/

/* FIXME: some SDL UIs use ffmpegdrv_formatlist directly */
#define ffmpegexedrv_formatlist ffmpegdrv_formatlist

static gfxoutputdrv_codec_t mp4_audio_codeclist[] = {
    { AV_CODEC_ID_AAC,          "AAC" },
    { AV_CODEC_ID_MP3,          "MP3" },
    { AV_CODEC_ID_AC3,          "AC3" },
    { 0, NULL }
};

static gfxoutputdrv_codec_t mp4_video_codeclist[] = {
    { AV_CODEC_ID_H264,         "H264" },
    { AV_CODEC_ID_H265,         "H265" },
    { 0, NULL }
};

static gfxoutputdrv_codec_t ogg_audio_codeclist[] = {
    { AV_CODEC_ID_FLAC,         "FLAC" },
    { 0, NULL }
};

static gfxoutputdrv_codec_t ogg_video_codeclist[] = {
    { AV_CODEC_ID_THEORA,       "Theora" },
    { 0, NULL }
};

static gfxoutputdrv_codec_t avi_audio_codeclist[] = {
    { AV_CODEC_ID_MP2,          "MP2" },
    { AV_CODEC_ID_MP3,          "MP3" },
    { AV_CODEC_ID_FLAC,         "FLAC" },
    { AV_CODEC_ID_PCM_S16LE,    "PCM uncompressed" },
    { 0, NULL }
};

static gfxoutputdrv_codec_t avi_video_codeclist[] = {
    { AV_CODEC_ID_MPEG4,        "MPEG4 (DivX)" },
    { AV_CODEC_ID_MPEG1VIDEO,   "MPEG1" },
    { AV_CODEC_ID_FFV1,         "FFV1 (lossless)" },
    { AV_CODEC_ID_H264,         "H264" },
    { AV_CODEC_ID_THEORA,       "Theora" },
    { 0, NULL }
};

static gfxoutputdrv_codec_t mp3_audio_codeclist[] = {
    { AV_CODEC_ID_MP3,          "mp3" },
    { 0, NULL }
};

static gfxoutputdrv_codec_t mp2_audio_codeclist[] = {
    { AV_CODEC_ID_MP2,          "mp2" },
    { 0, NULL }
};

#define VIDEO_OPTIONS \
    (GFXOUTPUTDRV_HAS_AUDIO_CODECS | \
     GFXOUTPUTDRV_HAS_VIDEO_CODECS | \
     GFXOUTPUTDRV_HAS_AUDIO_BITRATE | \
     GFXOUTPUTDRV_HAS_VIDEO_BITRATE | \
     GFXOUTPUTDRV_HAS_HALF_VIDEO_FRAMERATE)

#define AUDIO_OPTIONS \
    (GFXOUTPUTDRV_HAS_AUDIO_CODECS | \
     GFXOUTPUTDRV_HAS_AUDIO_BITRATE)

/* formatlist is filled from with available formats and codecs at init time */
gfxoutputdrv_format_t *ffmpegexedrv_formatlist = NULL;
static gfxoutputdrv_format_t output_formats_to_test[] =
{
    { "mp4",        mp4_audio_codeclist, mp4_video_codeclist, VIDEO_OPTIONS },
    { "ogg",        ogg_audio_codeclist, ogg_video_codeclist, VIDEO_OPTIONS },
    { "avi",        avi_audio_codeclist, avi_video_codeclist, VIDEO_OPTIONS },
    { "matroska",   mp4_audio_codeclist, mp4_video_codeclist, VIDEO_OPTIONS },
    { "wav",        avi_audio_codeclist, NULL,                AUDIO_OPTIONS },
    { "mp3",        mp3_audio_codeclist, NULL,                AUDIO_OPTIONS },
    { "mp2",        mp2_audio_codeclist, NULL,                AUDIO_OPTIONS },
    { NULL, NULL, NULL, 0 }
};

/******************************************************************************/

/* input video stream */
#define INPUT_VIDEO_BPP     3

/* time stamp unit of the Matroska stream: 10 us. The time stamps are
   computed from frame and sample counts, so the rounding never adds up. */
#define MKV_TICKS_PER_SECOND    100000
#define MKV_TIMESTAMP_SCALE_NS  (1000000000 / MKV_TICKS_PER_SECOND)

/* block time stamps are 16-bit offsets from the cluster's time stamp */
#define MKV_CLUSTER_SPAN        30000

#define MKV_TRACK_VIDEO     1
#define MKV_TRACK_AUDIO     2

/* how long to wait for ffmpeg to finish the file (ms) */
#define FFMPEG_FINISH_WAIT_STOP     3000
#define FFMPEG_FINISH_WAIT_EXIT     30000

/* input audio buffer (soundmovie), in samples (all channels) */
#define AUDIO_BUFFER_SAMPLES        0x400
#define AUDIO_BUFFER_MAX_CHANNELS   2

typedef struct {
    uint8_t *data;
    int linesize;
} VIDEOFrame;

static VIDEOFrame *video_st_frame = NULL;
static int video_width = -1;
static int video_height = -1;
static int video_enabled = 0;           /* the format has video and a codec is set */
static uint64_t video_frames_seen = 0;  /* frames offered by screenshot_record() */
static uint64_t video_frames_written = 0;
static int shader_video = 0;            /* frames are GPU shader pictures (rgb24, tagged) */
static uint64_t stream_start_frame = 0; /* emulated frame number where the stream starts */
static uint64_t stream_last_index = 0;
static unsigned long stream_gaps = 0;   /* frames the renderer didn't capture */
static long cycles_per_frame = 0;
static long cycles_per_second = 0;

static soundmovie_buffer_t ffmpegexedrv_audio_in;
static int audio_enabled = 0;           /* the format has audio and a codec is set */
static int audio_ready = 0;             /* sound device opened, rate known */
static uint64_t audio_samples_written = 0;  /* sample frames (all channels) */
static int audio_input_sample_rate = -1;
static int audio_input_channels = -1;

/* ffmpeg process */
static int ffmpeg_stdin = -1;           /* we write the Matroska stream here */
static int ffmpeg_stdout = -1;          /* ffmpeg's messages (stdout + stderr) */
static vice_pid_t ffmpeg_pid = VICE_PID_INVALID;
static vice_pid_t ffmpeg_finishing_pid = VICE_PID_INVALID;  /* stopped, still writing its file */
static int ffmpeg_running = 0;
static int ffmpeg_failed = 0;           /* a write failed: stop the recording */
static char ffmpeg_message[256];        /* last line ffmpeg printed */

static int64_t mkv_cluster_ts = -1;     /* time stamp of the open cluster, -1: none */

static char *outfilename = NULL;

log_t ffmpeg_log = LOG_DEFAULT;

/******************************************************************************/

static void ffmpegexedrv_shutdown(void);

/******************************************************************************/
/* resources */

static char *ffmpegexe_format = NULL;    /* FFMPEGFormat */
static int format_index;    /* FFMPEGFormat */
static int audio_codec;
static int video_codec;
static int audio_bitrate;
static int video_bitrate;
static int video_halve_framerate;

static int set_container_format(const char *val, void *param)
{
    int i;

    /* kludge to prevent crash at startup when using --help on the commandline */
    if (ffmpegexedrv_formatlist == NULL) {
        return 0;
    }

    format_index = -1;

    for (i = 0; ffmpegexedrv_formatlist[i].name != NULL; i++) {
        if (strcmp(val, ffmpegexedrv_formatlist[i].name) == 0) {
            format_index = i;
        }
    }

    if (format_index < 0) {
        return -1;
    }

    if (ffmpegexe_format) {
        lib_free(ffmpegexe_format);
        ffmpegexe_format = NULL;
    }
    util_string_set(&ffmpegexe_format, val);

    return 0;
}

static int set_audio_bitrate(int val, void *param)
{
    audio_bitrate = val;

    if ((audio_bitrate < VICE_FFMPEG_AUDIO_RATE_MIN)
        || (audio_bitrate > VICE_FFMPEG_AUDIO_RATE_MAX)) {
        audio_bitrate = VICE_FFMPEG_AUDIO_RATE_DEFAULT;
    }
    return 0;
}

static int set_video_bitrate(int val, void *param)
{
    video_bitrate = val;

    if ((video_bitrate < VICE_FFMPEG_VIDEO_RATE_MIN)
        || (video_bitrate > VICE_FFMPEG_VIDEO_RATE_MAX)) {
        video_bitrate = VICE_FFMPEG_VIDEO_RATE_DEFAULT;
    }
    return 0;
}

static int set_audio_codec(int val, void *param)
{
    audio_codec = val;
    return 0;
}

static int set_video_codec(int val, void *param)
{
    video_codec = val;
    return 0;
}

static int set_video_halve_framerate(int value, void *param)
{
    int val = value ? 1 : 0;

    if (video_halve_framerate != val && screenshot_is_recording()) {
        ui_error("Can't change framerate while recording. Try again later.");
        return 0;
    }

    video_halve_framerate = val;

    return 0;
}

/*---------- Resources ------------------------------------------------*/

static const resource_string_t resources_string[] = {
/* FIXME: register only here, not in the internal ffmpeg driver */
    { "FFMPEGFormat", "mp4", RES_EVENT_NO, NULL,
      &ffmpegexe_format, set_container_format, NULL },
    RESOURCE_STRING_LIST_END
};

static const resource_int_t resources_int[] = {
/* FIXME: register only here, not in the internal ffmpeg driver */
    { "FFMPEGAudioBitrate", VICE_FFMPEG_AUDIO_RATE_DEFAULT,
      RES_EVENT_NO, NULL,
      &audio_bitrate, set_audio_bitrate, NULL },
    { "FFMPEGVideoBitrate", VICE_FFMPEG_VIDEO_RATE_DEFAULT,
      RES_EVENT_NO, NULL,
      &video_bitrate, set_video_bitrate, NULL },
    { "FFMPEGAudioCodec", AV_CODEC_ID_AAC, RES_EVENT_NO, NULL,
      &audio_codec, set_audio_codec, NULL },
    { "FFMPEGVideoCodec", AV_CODEC_ID_H264, RES_EVENT_NO, NULL,
      &video_codec, set_video_codec, NULL },
    { "FFMPEGVideoHalveFramerate", 0, RES_EVENT_NO, NULL,
      &video_halve_framerate, set_video_halve_framerate, NULL },
    RESOURCE_INT_LIST_END
};

/* Driver API gfxoutputdrv_t.resources_init */
static int ffmpegexedrv_resources_init(void)
{
    ffmpeg_log = log_open("FFMPEG");

    if (resources_register_string(resources_string) < 0) {
        return -1;
    }

    return resources_register_int(resources_int);
}

/*---------- Commandline options --------------------------------------*/

static const cmdline_option_t cmdline_options[] =
{
/* FIXME: register only here, not in the internal ffmpeg driver */
    { "-ffmpegaudiobitrate", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "FFMPEGAudioBitrate", NULL,
      "<value>", "Set bitrate for audio stream in media file" },
    { "-ffmpegvideobitrate", SET_RESOURCE, CMDLINE_ATTRIB_NEED_ARGS,
      NULL, NULL, "FFMPEGVideoBitrate", NULL,
      "<value>", "Set bitrate for video stream in media file" },
    CMDLINE_LIST_END
};

/* Driver API gfxoutputdrv_t.cmdline_options_init */
static int ffmpegexedrv_cmdline_options_init(void)
{
    return cmdline_register_options(cmdline_options);
}

/******************************************************************************/
/* the ffmpeg process */

/* The ffmpeg command: ffmpeg(.exe) next to the VICE executable if there is
   one (the Windows builds can ship it there), else "ffmpeg" from the PATH. */
static char *ffmpeg_command_name(void)
{
#ifdef WINDOWS_COMPILE
    const char *prog = archdep_program_path();
    const char *sep = prog != NULL ? strrchr(prog, '\\') : NULL;

    if (sep != NULL) {
        char *dir = lib_strdup(prog);
        char *exe;

        dir[sep - prog + 1] = '\0';
        exe = util_concat(dir, "ffmpeg.exe", NULL);
        lib_free(dir);
        if (archdep_file_exists(exe)) {
            char *quoted = util_concat("\"", exe, "\"", NULL);
            lib_free(exe);
            return quoted;
        }
        lib_free(exe);
    }
#endif
    return lib_strdup("ffmpeg");
}

/* Quote a file name for the shell that runs the command. */
static char *quote_filename(const char *name)
{
#ifdef WINDOWS_COMPILE
    /* cmd.exe: Windows file names can not contain double quotes */
    return util_concat("\"", name, "\"", NULL);
#else
    /* sh: single quotes, each ' becomes '\'' */
    size_t len = strlen(name);
    char *out = lib_malloc(len * 4 + 3);
    char *p = out;
    size_t i;

    *p++ = '\'';
    for (i = 0; i < len; i++) {
        if (name[i] == '\'') {
            memcpy(p, "'\\''", 4);
            p += 4;
        } else {
            *p++ = name[i];
        }
    }
    *p++ = '\'';
    *p = '\0';
    return out;
#endif
}

/* Read what ffmpeg printed so far (never blocks), log it line by line and
   keep the first line for an error message. */
static void drain_ffmpeg_output(int fd)
{
    static char line[256];
    static size_t line_len = 0;
    char buf[512];
    int n;
    int i;

    if (fd < 0) {
        return;
    }
    for (;;) {
#ifdef WINDOWS_COMPILE
        DWORD avail = 0;
        HANDLE h = (HANDLE)_get_osfhandle(fd);
        if (h == INVALID_HANDLE_VALUE || !PeekNamedPipe(h, NULL, 0, NULL, &avail, NULL) || avail == 0) {
            break;
        }
        n = read(fd, buf, avail < sizeof(buf) ? (unsigned int)avail : (unsigned int)sizeof(buf));
#else
        n = (int)read(fd, buf, sizeof(buf));
#endif
        if (n <= 0) {
            break;
        }
        for (i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n' || c == '\r') {
                if (line_len > 0) {
                    line[line_len] = '\0';
                    log_message(ffmpeg_log, "ffmpeg: %s", line);
                    if (ffmpeg_message[0] == '\0') {
                        /* the first error names the cause, the rest follow from it */
                        strcpy(ffmpeg_message, line);
                    }
                    line_len = 0;
                }
            } else if (line_len < sizeof(line) - 1) {
                line[line_len++] = c;
            }
        }
    }
}

static void close_fd(int *fd)
{
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

/* Wait for an earlier ffmpeg that is still finishing its file. */
static void wait_for_finishing_ffmpeg(int timeout_ms)
{
    if (ffmpeg_finishing_pid != VICE_PID_INVALID) {
        if (wait_coproc(ffmpeg_finishing_pid, timeout_ms) < 0) {
            log_warning(ffmpeg_log, "ffmpeg did not finish its file in time, stopping it.");
            kill_coproc(ffmpeg_finishing_pid);
        }
        ffmpeg_finishing_pid = VICE_PID_INVALID;
    }
}

/* Check that "ffmpeg -version" runs and prints its banner. */
static int test_ffmpeg_executable(void)
{
    int fd_wr = -1;
    int fd_rd = -1;
    vice_pid_t pid = VICE_PID_INVALID;
    char output[0x100];
    size_t got = 0;
    char *name = ffmpeg_command_name();
    char *command = util_concat(name, " -hide_banner -version"
#ifndef WINDOWS_COMPILE
                                " 2>&1"
#endif
                                , NULL);
    int res = -1;

    lib_free(name);
    if (fork_coproc(&fd_wr, &fd_rd, command, &pid) < 0) {
        log_error(ffmpeg_log, "Cannot start '%s'.", command);
        lib_free(command);
        return -1;
    }
    close_fd(&fd_wr);
    /* the process exits right away: read until end of file */
    while (got < sizeof(output) - 1) {
        int n = (int)read(fd_rd, output + got, (unsigned int)(sizeof(output) - 1 - got));
        if (n <= 0) {
            break;
        }
        got += (size_t)n;
    }
    output[got] = '\0';
    close_fd(&fd_rd);
    if (wait_coproc(pid, 5000) < 0) {
        kill_coproc(pid);
    }
    if (strstr(output, "ffmpeg version") != NULL) {
        res = 0;
    } else {
        char *nl = strchr(output, '\n');
        if (nl != NULL) {
            *nl = '\0';
        }
        log_error(ffmpeg_log, "'%s' did not run ffmpeg: '%s'", command, output);
    }
    lib_free(command);
    return res;
}

/* write all of buf to ffmpeg's stdin; blocks while the pipe is full */
static int ffmpeg_write(const void *buf, size_t len)
{
    const uint8_t *p = buf;

    if (ffmpeg_failed || ffmpeg_stdin < 0) {
        return -1;
    }
    while (len > 0) {
        int n = (int)write(ffmpeg_stdin, p, (unsigned int)(len > 0x40000 ? 0x40000 : len));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            ffmpeg_failed = 1;
            drain_ffmpeg_output(ffmpeg_stdout);
            log_error(ffmpeg_log, "Writing to ffmpeg failed (ffmpeg stopped?)%s%s",
                      ffmpeg_message[0] ? ": " : "", ffmpeg_message);
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

/******************************************************************************/
/* the Matroska stream */

typedef struct {
    uint8_t data[512];
    size_t len;
} mkv_buf_t;

static void mkv_bytes(mkv_buf_t *b, const void *data, size_t len)
{
    if (b->len + len <= sizeof(b->data)) {
        memcpy(b->data + b->len, data, len);
        b->len += len;
    }
}

/* EBML variable length size */
static void mkv_size(mkv_buf_t *b, uint64_t n)
{
    uint8_t out[8];
    int len;
    int i;

    for (len = 1; len < 8; len++) {
        if (n < ((uint64_t)1 << (7 * len)) - 1) {
            break;
        }
    }
    for (i = len - 1; i >= 0; i--) {
        out[i] = (uint8_t)(n & 0xff);
        n >>= 8;
    }
    out[0] |= (uint8_t)(0x80 >> (len - 1));
    mkv_bytes(b, out, (size_t)len);
}

static void mkv_unknown_size(mkv_buf_t *b)
{
    static const uint8_t unknown[8] = { 0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    mkv_bytes(b, unknown, sizeof(unknown));
}

/* element id (1-4 bytes, given with its length marker) */
static void mkv_id(mkv_buf_t *b, uint32_t id)
{
    uint8_t out[4];
    int len = id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1;
    int i;

    for (i = len - 1; i >= 0; i--) {
        out[i] = (uint8_t)(id & 0xff);
        id >>= 8;
    }
    mkv_bytes(b, out, (size_t)len);
}

static void mkv_element(mkv_buf_t *b, uint32_t id, const mkv_buf_t *payload)
{
    mkv_id(b, id);
    mkv_size(b, payload->len);
    mkv_bytes(b, payload->data, payload->len);
}

static void mkv_uint(mkv_buf_t *b, uint32_t id, uint64_t v)
{
    uint8_t out[8];
    int len = 1;
    int i;

    while (len < 8 && (v >> (8 * len)) != 0) {
        len++;
    }
    for (i = len - 1; i >= 0; i--) {
        out[i] = (uint8_t)(v & 0xff);
        v >>= 8;
    }
    mkv_id(b, id);
    mkv_size(b, (uint64_t)len);
    mkv_bytes(b, out, (size_t)len);
}

static void mkv_string(mkv_buf_t *b, uint32_t id, const char *s)
{
    mkv_id(b, id);
    mkv_size(b, strlen(s));
    mkv_bytes(b, s, strlen(s));
}

static void mkv_float(mkv_buf_t *b, uint32_t id, double v)
{
    uint8_t out[8];
    uint64_t bits;
    int i;

    memcpy(&bits, &v, sizeof(bits));
    for (i = 7; i >= 0; i--) {
        out[i] = (uint8_t)(bits & 0xff);
        bits >>= 8;
    }
    mkv_id(b, id);
    mkv_size(b, 8);
    mkv_bytes(b, out, 8);
}

/* EBML header, Segment (unknown size), Info and Tracks */
static int mkv_write_header(void)
{
    mkv_buf_t out, el, sub, track;

    memset(&out, 0, sizeof(out));

    memset(&el, 0, sizeof(el));
    mkv_uint(&el, 0x4286, 1);           /* EBMLVersion */
    mkv_uint(&el, 0x42f7, 1);           /* EBMLReadVersion */
    mkv_uint(&el, 0x42f2, 4);           /* EBMLMaxIDLength */
    mkv_uint(&el, 0x42f3, 8);           /* EBMLMaxSizeLength */
    mkv_string(&el, 0x4282, "matroska");/* DocType */
    mkv_uint(&el, 0x4287, 4);           /* DocTypeVersion */
    mkv_uint(&el, 0x4285, 2);           /* DocTypeReadVersion */
    mkv_element(&out, 0x1a45dfa3, &el); /* EBML */

    mkv_id(&out, 0x18538067);           /* Segment, size unknown (live) */
    mkv_unknown_size(&out);

    memset(&el, 0, sizeof(el));
    mkv_uint(&el, 0x2ad7b1, MKV_TIMESTAMP_SCALE_NS);  /* TimestampScale */
    mkv_string(&el, 0x4d80, "VICE");    /* MuxingApp */
    mkv_string(&el, 0x5741, "VICE");    /* WritingApp */
    mkv_element(&out, 0x1549a966, &el); /* Info */

    memset(&el, 0, sizeof(el));
    if (video_enabled) {
        memset(&track, 0, sizeof(track));
        mkv_uint(&track, 0xd7, MKV_TRACK_VIDEO);    /* TrackNumber */
        mkv_uint(&track, 0x73c5, MKV_TRACK_VIDEO);  /* TrackUID */
        mkv_uint(&track, 0x83, 1);                  /* TrackType: video */
        mkv_uint(&track, 0x9c, 0);                  /* FlagLacing */
        mkv_string(&track, 0x86, "V_UNCOMPRESSED"); /* CodecID */
        memset(&sub, 0, sizeof(sub));
        mkv_uint(&sub, 0xb0, (uint64_t)video_width);    /* PixelWidth */
        mkv_uint(&sub, 0xba, (uint64_t)video_height);   /* PixelHeight */
        mkv_id(&sub, 0x2eb524);                         /* ColourSpace: rgb24 */
        mkv_size(&sub, 4);
        mkv_bytes(&sub, "RGB\x18", 4);
        mkv_element(&track, 0xe0, &sub);            /* Video */
        mkv_element(&el, 0xae, &track);             /* TrackEntry */
    }
    if (audio_enabled) {
        memset(&track, 0, sizeof(track));
        mkv_uint(&track, 0xd7, MKV_TRACK_AUDIO);
        mkv_uint(&track, 0x73c5, MKV_TRACK_AUDIO);
        mkv_uint(&track, 0x83, 2);                  /* TrackType: audio */
        mkv_uint(&track, 0x9c, 0);
        mkv_string(&track, 0x86, "A_PCM/INT/LIT");
        memset(&sub, 0, sizeof(sub));
        mkv_float(&sub, 0xb5, (double)audio_input_sample_rate);     /* SamplingFrequency */
        mkv_uint(&sub, 0x9f, (uint64_t)audio_input_channels);       /* Channels */
        mkv_uint(&sub, 0x6264, 16);                                 /* BitDepth */
        mkv_element(&track, 0xe1, &sub);            /* Audio */
        mkv_element(&el, 0xae, &track);
    }
    mkv_element(&out, 0x1654ae6b, &el); /* Tracks */

    return ffmpeg_write(out.data, out.len);
}

/* one SimpleBlock (a new Cluster first when the time stamp is out of range) */
static int mkv_write_block(int track, int64_t ts, const void *data, size_t len)
{
    mkv_buf_t out;
    int64_t rel;
    uint8_t head[4];

    memset(&out, 0, sizeof(out));
    if (mkv_cluster_ts < 0 || ts - mkv_cluster_ts >= MKV_CLUSTER_SPAN || ts - mkv_cluster_ts <= -MKV_CLUSTER_SPAN) {
        mkv_cluster_ts = ts;
        mkv_id(&out, 0x1f43b675);       /* Cluster, size unknown */
        mkv_unknown_size(&out);
        mkv_uint(&out, 0xe7, (uint64_t)mkv_cluster_ts);     /* Timestamp */
    }
    rel = ts - mkv_cluster_ts;
    head[0] = (uint8_t)(0x80 | track);  /* track number as EBML vint */
    head[1] = (uint8_t)((rel >> 8) & 0xff);
    head[2] = (uint8_t)(rel & 0xff);
    head[3] = 0x80;                     /* keyframe */
    mkv_id(&out, 0xa3);                 /* SimpleBlock */
    mkv_size(&out, len + sizeof(head));
    mkv_bytes(&out, head, sizeof(head));
    if (ffmpeg_write(out.data, out.len) < 0) {
        return -1;
    }
    return ffmpeg_write(data, len);
}

/******************************************************************************/

static int start_ffmpeg_executable(void)
{
    char *name;
    char *quoted;
    char *command;
    char video_opts[0x100] = "";
    char audio_opts[0x100] = "";

    wait_for_finishing_ffmpeg(FFMPEG_FINISH_WAIT_EXIT);

    if (video_enabled) {
        long den = cycles_per_frame * (video_halve_framerate ? 2 : 1);
        /* exact frame rate as a fraction, e.g. 985248/19656 for a PAL C64 */
        /* the shader picture (scanlines, mask) needs far more than the
           default rate for a plain C64 picture */
        sprintf(video_opts, "-c:v %s -b:v %d -r %ld/%ld ",
                av_codec_get_option(video_codec),
                shader_video && video_bitrate < 20000000 ? 30000000 : video_bitrate,
                cycles_per_second, den);
        if (video_codec != AV_CODEC_ID_FFV1) {
            /* Standard 4:2:0, which every player decodes (from RGB input
               x264 would pick 4:4:4, which e.g. browsers and the Windows
               player can not play). 4:2:0 halves the colour resolution, so
               the picture is doubled first (sharp pixels): the colour then
               keeps the full C64 resolution. FFV1 stays lossless RGB. */
            strcat(video_opts, "-vf scale=iw*2:ih*2:flags=neighbor -pix_fmt yuv420p ");
        }
    }
    if (audio_enabled) {
        int out_rate = 0;
        /* the stream carries the samples per emulated second (not 48000 when
           the speed is not 100 %): let ffmpeg resample to the usual rate,
           which every audio codec supports */
        if (resources_get_int("SoundSampleRate", &out_rate) < 0 || out_rate <= 0) {
            out_rate = audio_input_sample_rate;
        }
        sprintf(audio_opts, "-c:a %s -b:a %d -ar %d ",
                av_codec_get_option(audio_codec), audio_bitrate, out_rate);
    }

    name = ffmpeg_command_name();
    quoted = quote_filename(outfilename);
    command = lib_msprintf("%s -hide_banner -nostdin -nostats -loglevel error "
                           "-f matroska -i pipe:0 "
                           "-y -f %s %s%s%s"
#ifndef WINDOWS_COMPILE
                           " 2>&1"
#endif
                           , name, ffmpegexe_format, video_opts, audio_opts, quoted);
    lib_free(name);
    lib_free(quoted);

    log_message(ffmpeg_log, "starting: %s", command);
    ffmpeg_message[0] = '\0';
    ffmpeg_failed = 0;
    mkv_cluster_ts = -1;
    if (fork_coproc(&ffmpeg_stdin, &ffmpeg_stdout, command, &ffmpeg_pid) < 0) {
        log_error(ffmpeg_log, "Cannot start '%s'.", command);
        lib_free(command);
        return -1;
    }
    lib_free(command);
#ifndef WINDOWS_COMPILE
    /* ffmpeg's messages are read without blocking */
    fcntl(ffmpeg_stdout, F_SETFL, fcntl(ffmpeg_stdout, F_GETFL) | O_NONBLOCK);
#endif
    ffmpeg_running = 1;
    /* shader frames come tagged with their emulated frame: this one is 0 */
    stream_start_frame = screenshot_frame_counter();

    if (mkv_write_header() < 0) {
        return -1;
    }
    log_message(ffmpeg_log, "recording %dx%d video, %d Hz %d channel audio to '%s'",
                video_enabled ? video_width : 0, video_enabled ? video_height : 0,
                audio_enabled ? audio_input_sample_rate : 0,
                audio_enabled ? audio_input_channels : 0, outfilename);
    return 0;
}

/* Close ffmpeg's input: it then finishes the file and exits by itself. */
static void stop_ffmpeg_executable(void)
{
    if (!ffmpeg_running) {
        return;
    }
    ffmpeg_running = 0;
    close_fd(&ffmpeg_stdin);
    if (wait_coproc(ffmpeg_pid, FFMPEG_FINISH_WAIT_STOP) < 0) {
        /* still writing: it gets more time before the next recording or exit */
        ffmpeg_finishing_pid = ffmpeg_pid;
    }
    ffmpeg_pid = VICE_PID_INVALID;
    drain_ffmpeg_output(ffmpeg_stdout);
    close_fd(&ffmpeg_stdout);
    log_message(ffmpeg_log, "stopped: %" PRIu64 " video frames, %" PRIu64 " audio samples",
                video_frames_written, audio_samples_written);
}

/*****************************************************************************
   audio stream
 *****************************************************************************/

/* Soundmovie API soundmovie_funcs_t.init */
static int ffmpegexe_soundmovie_init(int speed, int channels, soundmovie_buffer_t ** audio_in)
{
    DBG(("ffmpegexe_soundmovie_init(speed: %d channels: %d)", speed, channels));

    if (channels < 1 || channels > AUDIO_BUFFER_MAX_CHANNELS) {
        log_error(ffmpeg_log, "unsupported number of audio channels: %d", channels);
        return -1;
    }

    if (ffmpeg_running && (speed != audio_input_sample_rate || channels != audio_input_channels)) {
        /* the sound settings changed during the recording: the stream can't
           change its audio format, so the recording ends here */
        log_warning(ffmpeg_log, "sound settings changed (%d Hz %d ch), stopping the recording", speed, channels);
        ffmpeg_failed = 1;
        return -1;
    }

    ffmpegexedrv_audio_in.size = AUDIO_BUFFER_SAMPLES * channels;
    ffmpegexedrv_audio_in.used = 0;
    if (ffmpegexedrv_audio_in.buffer == NULL) {
        ffmpegexedrv_audio_in.buffer = lib_malloc(AUDIO_BUFFER_SAMPLES * AUDIO_BUFFER_MAX_CHANNELS * sizeof(int16_t));
    }
    *audio_in = &ffmpegexedrv_audio_in;

    audio_input_sample_rate = speed;
    audio_input_channels = channels;
    audio_ready = 1;

    /* the audio format is known now: the stream can start */
    if (!ffmpeg_running && !ffmpeg_failed) {
        if (start_ffmpeg_executable() < 0) {
            ffmpeg_failed = 1;
            return -1;
        }
    }
    return 0;
}

/* Soundmovie API soundmovie_funcs_t.encode */
static int ffmpegexe_soundmovie_encode(soundmovie_buffer_t *audio_in)
{
    int frames;
    int64_t ts;
    const void *data = audio_in->buffer;
#ifdef WORDS_BIGENDIAN
    static int16_t swapped[AUDIO_BUFFER_SAMPLES * AUDIO_BUFFER_MAX_CHANNELS];
    int i;
#endif

    if (!ffmpeg_running || ffmpeg_failed || !audio_enabled || audio_in->used <= 0) {
        audio_in->used = 0;
        return 0;
    }
    frames = audio_in->used / audio_input_channels;
#ifdef WORDS_BIGENDIAN
    /* A_PCM/INT/LIT is little endian */
    for (i = 0; i < audio_in->used; i++) {
        uint16_t v = (uint16_t)audio_in->buffer[i];
        swapped[i] = (int16_t)((v >> 8) | (v << 8));
    }
    data = swapped;
#endif
    ts = (int64_t)((audio_samples_written * MKV_TICKS_PER_SECOND + (uint64_t)audio_input_sample_rate / 2)
                   / (uint64_t)audio_input_sample_rate);
    if (mkv_write_block(MKV_TRACK_AUDIO, ts, data, (size_t)frames * audio_input_channels * sizeof(int16_t)) < 0) {
        audio_in->used = 0;
        return -1;
    }
    audio_samples_written += (uint64_t)frames;
    audio_in->used = 0;
    return 0;
}

/* Soundmovie API soundmovie_funcs_t.close */
static void ffmpegexe_soundmovie_close(void)
{
    DBG(("ffmpegexe_soundmovie_close"));
    /* the sound device closed (e.g. sound settings changed): the audio
       format may change, so the recording stops */
    screenshot_stop_recording();
}

static soundmovie_funcs_t ffmpegexedrv_soundmovie_funcs = {
    ffmpegexe_soundmovie_init,
    ffmpegexe_soundmovie_encode,
    ffmpegexe_soundmovie_close
};

/*****************************************************************************
   video stream
 *****************************************************************************/

static int video_fill_rgb_image(screenshot_t *screenshot, VIDEOFrame *pic)
{
    int x, y;
    int dx, dy;
    int colnum;
    int bufferoffset;
    int x_dim = screenshot->width;
    int y_dim = screenshot->height;
    int pix = 0;
    /* center the screenshot in the video */
    pic->linesize = video_width * INPUT_VIDEO_BPP;
    dx = (video_width - x_dim) / 2;
    dy = (video_height - y_dim) / 2;

    if (screenshot->rgb24 != NULL) {
        /* a GPU shader picture: RGB rows, cut to the video size */
        const uint8_t *src = screenshot->rgb24
                             + ((dy < 0 ? -dy : 0) * x_dim + (dx < 0 ? -dx : 0)) * 3;

        for (y = 0; y < video_height && y < y_dim; y++) {
            memcpy(pic->data + pix, src, (size_t)(video_width < x_dim ? video_width : x_dim) * 3);
            src += x_dim * 3;
            pix += pic->linesize;
        }
        return 0;
    }
    bufferoffset = screenshot->x_offset + (dx < 0 ? -dx : 0)
        + (screenshot->y_offset + (dy < 0 ? -dy : 0)) * screenshot->draw_buffer_line_size;

    for (y = 0; y < video_height; y++) {
        for (x = 0; x < video_width; x++) {
            colnum = screenshot->draw_buffer[bufferoffset + x];
            pic->data[pix + INPUT_VIDEO_BPP * x] = screenshot->palette->entries[colnum].red;
            pic->data[pix + INPUT_VIDEO_BPP * x + 1] = screenshot->palette->entries[colnum].green;
            pic->data[pix + INPUT_VIDEO_BPP * x + 2] = screenshot->palette->entries[colnum].blue;
        }
        bufferoffset += screenshot->draw_buffer_line_size;
        pix += pic->linesize;
    }

    return 0;
}

static VIDEOFrame* video_alloc_picture(int bpp, int width, int height)
{
    VIDEOFrame *picture;

    picture = lib_malloc(sizeof(VIDEOFrame));
    picture->data = lib_malloc((size_t)(bpp * width * height));
    picture->linesize = width;
    return picture;
}

static void video_free_picture(VIDEOFrame *picture)
{
    lib_free(picture->data);
    lib_free(picture);
}

/*****************************************************************************/

/* Driver API gfxoutputdrv_t.close */
static int ffmpegexedrv_close(screenshot_t *screenshot)
{
    DBG(("ffmpegexedrv_close"));

    if (shader_video) {
        log_message(ffmpeg_log, "GPU shader video: %lu frames written, %lu missing",
                    (unsigned long)video_frames_written, stream_gaps);
    }

    soundmovie_stop();
    stop_ffmpeg_executable();

    if (video_st_frame != NULL) {
        video_free_picture(video_st_frame);
        video_st_frame = NULL;
    }
    if (ffmpegexedrv_audio_in.buffer != NULL) {
        lib_free(ffmpegexedrv_audio_in.buffer);
        ffmpegexedrv_audio_in.buffer = NULL;
    }
    ffmpegexedrv_audio_in.size = 0;
    ffmpegexedrv_audio_in.used = 0;
    audio_ready = 0;

    if (outfilename) {
        lib_free(outfilename);
        outfilename = NULL;
    }

    return 0;
}

/* Driver API gfxoutputdrv_t.save */
/* called once to start recording video+audio */
static int ffmpegexedrv_save(screenshot_t *screenshot, const char *filename)
{
    gfxoutputdrv_format_t *format;

    DBG(("ffmpegexedrv_save(%s)", filename));

    if (format_index < 0) {
        return -1;
    }
    format = &ffmpegexedrv_formatlist[format_index];

    wait_for_finishing_ffmpeg(FFMPEG_FINISH_WAIT_EXIT);

    if (test_ffmpeg_executable() < 0) {
        ui_error("The ffmpeg program could not be started.\n\n"
                 "Install ffmpeg so that it is found in the PATH"
#ifdef WINDOWS_COMPILE
                 ", or put ffmpeg.exe next to the VICE program"
#endif
                 ".");
        /* Do not return -1: that would pop up a second error message. The
           recording is not started. */
        screenshot_stop_recording();
        return 0;
    }

    video_enabled = (format->video_codecs != NULL) && (video_codec != AV_CODEC_ID_NONE);
    audio_enabled = (format->audio_codecs != NULL) && (audio_codec != AV_CODEC_ID_NONE);
    if (!video_enabled && !audio_enabled) {
        ui_error("Nothing to record: no video or audio codec selected.");
        screenshot_stop_recording();
        return 0;
    }

    outfilename = lib_strdup(filename);

    shader_video = screenshot->rgb24 != NULL;
    stream_gaps = 0;
    stream_last_index = 0;
    if (shader_video) {
        /* GPU shader picture: keep its size (even, for 4:2:0) */
        video_width = screenshot->width & ~1;
        video_height = screenshot->height & ~1;
    } else {
        /* resolution should be a multiple of 16 (the image is cut to fit) */
        video_width = screenshot->width & ~0xf;
        video_height = screenshot->height & ~0xf;
    }
    cycles_per_frame = machine_get_cycles_per_frame();
    cycles_per_second = machine_get_cycles_per_second();
    video_st_frame = video_alloc_picture(INPUT_VIDEO_BPP, video_width, video_height);
    video_frames_seen = 0;
    video_frames_written = 0;
    audio_samples_written = 0;
    audio_ready = 0;
    ffmpeg_failed = 0;

    if (audio_enabled) {
        /* ffmpeg starts once the sound device reports its rate
           (ffmpegexe_soundmovie_init) */
        soundmovie_start(&ffmpegexedrv_soundmovie_funcs);
    } else if (start_ffmpeg_executable() < 0) {
        ui_error("Could not start ffmpeg for the recording.");
        screenshot_stop_recording();
        return 0;
    }

    return 0;
}

/* Driver API gfxoutputdrv_t.record */
/* triggered by screenshot_record, called once per emulated frame (not in warp) */
static int ffmpegexedrv_record(screenshot_t *screenshot)
{
    int64_t ts;
    uint64_t frame;

    if (ffmpeg_failed) {
        if (ffmpeg_message[0] != '\0') {
            ui_error("Video recording stopped, ffmpeg reported:\n%s", ffmpeg_message);
        } else {
            ui_error("Video recording stopped: ffmpeg did not accept the data.");
        }
        return -1;
    }
    if (!ffmpeg_running) {
        /* waiting for the sound device: frames before the start are not recorded */
        return 0;
    }
    if (audio_enabled && audio_ready
        && (int)(sound_get_emulated_sample_rate() + 0.5) != audio_input_sample_rate) {
        ui_error("Video recording stopped: the emulation speed changed.\n\n"
                 "The sound rate of a recording can not change during the recording.");
        return -1;
    }

    drain_ffmpeg_output(ffmpeg_stdout);

    if (!video_enabled) {
        return 0;
    }

    if (screenshot->frame_tag != 0) {
        /* a shader frame: its time comes from its emulated frame number, so
           frames that arrive late keep their place next to the sound */
        uint64_t f = screenshot->frame_tag - 1;

        if (f < stream_start_frame) {
            return 0;   /* emulated before the recording started */
        }
        frame = f - stream_start_frame;
        if (video_halve_framerate && (frame & 1)) {
            return 0;
        }
        if (video_frames_written > 0 && frame > stream_last_index + (video_halve_framerate ? 2 : 1)) {
            stream_gaps += (unsigned long)((frame - stream_last_index) / (video_halve_framerate ? 2 : 1) - 1);
        }
        stream_last_index = frame;
    } else {
        video_frames_seen++;
        if (video_halve_framerate && (video_frames_seen & 1) == 0) {
            /* drop every second frame */
            return 0;
        }

        frame = video_frames_written * (video_halve_framerate ? 2 : 1);
    }
    ts = (int64_t)((frame * (uint64_t)cycles_per_frame * MKV_TICKS_PER_SECOND + (uint64_t)cycles_per_second / 2)
                   / (uint64_t)cycles_per_second);

    video_fill_rgb_image(screenshot, video_st_frame);
    if (mkv_write_block(MKV_TRACK_VIDEO, ts, video_st_frame->data,
                        (size_t)(video_width * video_height * INPUT_VIDEO_BPP)) < 0) {
        ui_error("Video recording stopped: writing to ffmpeg failed.%s%s",
                 ffmpeg_message[0] ? "\nffmpeg: " : "", ffmpeg_message);
        return -1;
    }
    video_frames_written++;
    return 0;
}

/* Driver API gfxoutputdrv_t.write */
static int ffmpegexedrv_write(screenshot_t *screenshot)
{
    DBG(("ffmpegexedrv_write"));
    return 0;
}

/******************************************************************************/

static gfxoutputdrv_t ffmpegexe_drv = {
    GFXOUTPUTDRV_TYPE_VIDEO,
    "FFMPEG",
    "FFMPEG (Executable)",
    NULL,
    NULL, /* filled in get_formats_and_codecs */
    NULL, /* open */
    ffmpegexedrv_close,
    ffmpegexedrv_write,
    ffmpegexedrv_save,
    NULL,
    ffmpegexedrv_record,
    ffmpegexedrv_shutdown,
    ffmpegexedrv_resources_init,
    ffmpegexedrv_cmdline_options_init
#ifdef FEATURE_CPUMEMHISTORY
    , NULL
#endif
};

/* gfxoutputdrv_t.shutdown */
static void ffmpegexedrv_shutdown(void)
{
    int i = 0;

    DBG(("ffmpegexedrv_shutdown"));

    /* let ffmpeg finish the file instead of killing it: a killed ffmpeg
       leaves an unplayable file (no index) */
    stop_ffmpeg_executable();
    wait_for_finishing_ffmpeg(FFMPEG_FINISH_WAIT_EXIT);

    if (ffmpegexe_drv.formatlist != NULL) {

        while (ffmpegexe_drv.formatlist[i].name != NULL) {
            lib_free(ffmpegexe_drv.formatlist[i].name);
            if (ffmpegexe_drv.formatlist[i].audio_codecs != NULL) {
                lib_free(ffmpegexe_drv.formatlist[i].audio_codecs);
            }
            if (ffmpegexe_drv.formatlist[i].video_codecs != NULL) {
                lib_free(ffmpegexe_drv.formatlist[i].video_codecs);
            }
            i++;
        }
        if (ffmpegexe_drv.formatlist) {
            lib_free(ffmpegexe_drv.formatlist);
            ffmpegexe_drv.formatlist = NULL;
        }
    }

    if (ffmpegexe_format) {
        lib_free(ffmpegexe_format);
        ffmpegexe_format = NULL;
    }
}

/* FIXME: This should interrogate the ffmpeg binary and list all available
          formats and codecs */
static void get_formats_and_codecs(void)
{
    int i, j, ai = 0, vi = 0, f;
    gfxoutputdrv_codec_t *audio_codec_list;
    gfxoutputdrv_codec_t *video_codec_list;
    gfxoutputdrv_codec_t *ac, *vc;

    f = 0;
    ffmpegexedrv_formatlist = lib_malloc(sizeof(gfxoutputdrv_format_t));

    for (i = 0; output_formats_to_test[i].name != NULL; i++) {
            audio_codec_list = NULL;
            video_codec_list = NULL;
            if (output_formats_to_test[i].audio_codecs != NULL) {
                ai = 0;
                audio_codec_list = lib_malloc(sizeof(gfxoutputdrv_codec_t));
                ac = output_formats_to_test[i].audio_codecs;
                for (j = 0; ac[j].name != NULL; j++) {
                    DBG(("audio_codec_list[%d].name='%s'\n", ai, ac[j].name));
                    audio_codec_list[ai++] = ac[j];
                    audio_codec_list = lib_realloc(audio_codec_list, (ai + 1) * sizeof(gfxoutputdrv_codec_t));
                }
                audio_codec_list[ai].name = NULL;
            }
            if (output_formats_to_test[i].video_codecs != NULL) {
                vi = 0;
                video_codec_list = lib_malloc(sizeof(gfxoutputdrv_codec_t));
                vc = output_formats_to_test[i].video_codecs;
                for (j = 0; vc[j].name != NULL; j++) {
                    DBG(("video_codec_list[%d].name='%s'", vi, output_formats_to_test[i].video_codecs[j].name));
                    video_codec_list[vi++] = output_formats_to_test[i].video_codecs[j];
                    video_codec_list = lib_realloc(video_codec_list, (vi + 1) * sizeof(gfxoutputdrv_codec_t));
                }
                video_codec_list[vi].name = NULL;
            }
            if (((audio_codec_list == NULL) || (ai > 0)) && ((video_codec_list == NULL) || (vi > 0))) {
                ffmpegexedrv_formatlist[f].flags = output_formats_to_test[i].flags;
                ffmpegexedrv_formatlist[f].name = lib_strdup(output_formats_to_test[i].name);
                DBG(("ffmpegexedrv_formatlist[%d].name='%s'", f, ffmpegexedrv_formatlist[f].name));
                ffmpegexedrv_formatlist[f].audio_codecs = audio_codec_list;
                ffmpegexedrv_formatlist[f++].video_codecs = video_codec_list;
                ffmpegexedrv_formatlist = lib_realloc(ffmpegexedrv_formatlist, (f + 1) * sizeof(gfxoutputdrv_format_t));
            }
    }
    ffmpegexedrv_formatlist[f].name = NULL;
    ffmpegexe_drv.formatlist = ffmpegexedrv_formatlist;
}

/* public, init this output driver */
void gfxoutput_init_ffmpegexe(int help)
{
    if (help) {
        gfxoutput_register(&ffmpegexe_drv);
        return;
    }

    get_formats_and_codecs();

    gfxoutput_register(&ffmpegexe_drv);
}
