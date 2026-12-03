/** \file   sidprofilefile.c
 * \brief   reSIDfp 6581 chip profile files (XML)
 *
 * A chip profile can be published as a small XML file and imported, so new
 * profiles don't need a new VICE release:
 *
 * \code
 * <?xml version="1.0" encoding="UTF-8"?>
 * <vice-sid-profile level="1" release="3.10-gsync-16">
 *   <name>6581 0784 Trurl</name>
 *   <chip>MOS 6581 0784 KOREA AH065103</chip>
 *   <description>Free text.</description>
 *   <setting resource="SidResid6581FilterRange" value="700"/>
 *   ...
 * </vice-sid-profile>
 * \endcode
 *
 * level: the profile level the file needs (SID_PROFILE_LEVEL); a build with a
 * lower level refuses the file. release: only shown in that message. Every
 * setting must be one of the allowed resources, an integer, named once.
 * Unknown elements or attributes are errors too, so a typing error never
 * changes the sound silently. Only GLib is used here (no resources), so the
 * parser can be tested on its own.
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

#ifndef SID_PROFILE_FILE_TEST
#include "vice.h"
#endif

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include <glib.h>
#include <glib/gstdio.h>

#include "sidprofilefile.h"

/** \brief  Parser state */
typedef struct {
    sid_profile_file_t *p;          /**< result being filled */
    const char * const *allowed;    /**< allowed resource names */
    int build_level;                /**< this build's level */
    int depth;                      /**< element depth (root = 1) */
    int seen_root;                  /**< root element seen */
    const char *text_target;        /**< "name", "chip", "description" or NULL */
    GString *text;                  /**< text of the current text element */
    GString *values;                /**< "Res=val;..." so far */
    GHashTable *named;              /**< resources set so far */
    int count;                      /**< settings so far */
} parse_state_t;

static void set_error(GError **error, const char *fmt, ...) G_GNUC_PRINTF(2, 3);

static void set_error(GError **error, const char *fmt, ...)
{
    va_list ap;
    char *msg;

    va_start(ap, fmt);
    msg = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    g_set_error_literal(error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT, msg);
    g_free(msg);
}

/** \brief  Whole-string decimal integer in int range (spaces around it are
 *          fine, anything else is not) */
static gboolean parse_int(const char *s, int *out)
{
    char *end;
    long v;

    if (s == NULL) {
        return FALSE;
    }
    while (g_ascii_isspace(*s)) {
        s++;
    }
    if (*s == '\0') {
        return FALSE;
    }
    errno = 0;
    v = strtol(s, &end, 10);
    while (g_ascii_isspace(*end)) {
        end++;
    }
    if (*end != '\0' || errno != 0 || v < INT_MIN || v > INT_MAX) {
        return FALSE;
    }
    *out = (int)v;
    return TRUE;
}

/** \brief  Text with control characters made spaces, spaces trimmed */
static char *clean_text(const char *s)
{
    char *t = g_strdup(s);
    char *c;

    for (c = t; *c != '\0'; c++) {
        if ((unsigned char)*c < 0x20 || *c == 0x7f) {
            *c = ' ';
        }
    }
    return g_strstrip(t);
}

static gboolean is_allowed(const parse_state_t *st, const char *name)
{
    int i;

    for (i = 0; st->allowed[i] != NULL; i++) {
        if (strcmp(st->allowed[i], name) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static void on_start(GMarkupParseContext *ctx, const char *element,
                     const char **attr_names, const char **attr_values,
                     gpointer data, GError **error)
{
    parse_state_t *st = data;
    int i;

    st->depth++;
    if (st->depth == 1) {
        const char *level = NULL;

        if (strcmp(element, "vice-sid-profile") != 0) {
            set_error(error, "not a VICE SID profile (the file starts with <%s>)", element);
            return;
        }
        st->seen_root = 1;
        for (i = 0; attr_names[i] != NULL; i++) {
            if (strcmp(attr_names[i], "level") == 0) {
                level = attr_values[i];
            } else if (strcmp(attr_names[i], "release") == 0) {
                g_free(st->p->release);
                st->p->release = clean_text(attr_values[i]);
            } else {
                set_error(error, "unknown attribute '%s' in <vice-sid-profile>", attr_names[i]);
                return;
            }
        }
        if (!parse_int(level, &st->p->level) || st->p->level < 1) {
            set_error(error, "the profile has no valid level (level=\"1\" or higher)");
            return;
        }
        /* checked first, so an older VICE says "too new", not "unknown setting" */
        if (st->p->level > st->build_level) {
            set_error(error, "this profile needs a newer VICE%s%s (profile level %d, "
                      "this VICE reads up to level %d)",
                      st->p->release != NULL ? ": vice-gsync " : "",
                      st->p->release != NULL ? st->p->release : "",
                      st->p->level, st->build_level);
            return;
        }
        return;
    }
    if (st->depth > 2) {
        set_error(error, "unexpected <%s> inside another element", element);
        return;
    }
    if (strcmp(element, "name") == 0 || strcmp(element, "chip") == 0
            || strcmp(element, "description") == 0) {
        if (attr_names[0] != NULL) {
            set_error(error, "<%s> takes no attributes", element);
            return;
        }
        st->text_target = (element[0] == 'n') ? "name" : (element[0] == 'c') ? "chip" : "description";
        g_string_truncate(st->text, 0);
        return;
    }
    if (strcmp(element, "setting") == 0) {
        const char *res = NULL;
        const char *val = NULL;
        int v;

        for (i = 0; attr_names[i] != NULL; i++) {
            if (strcmp(attr_names[i], "resource") == 0) {
                res = attr_values[i];
            } else if (strcmp(attr_names[i], "value") == 0) {
                val = attr_values[i];
            } else {
                set_error(error, "unknown attribute '%s' in <setting>", attr_names[i]);
                return;
            }
        }
        if (res == NULL || val == NULL) {
            set_error(error, "a <setting> needs resource=\"...\" and value=\"...\"");
            return;
        }
        if (!is_allowed(st, res)) {
            set_error(error, "'%s' is not a setting a SID profile may change", res);
            return;
        }
        if (!parse_int(val, &v)) {
            set_error(error, "%s: '%s' is not a whole number", res, val);
            return;
        }
        if (g_hash_table_contains(st->named, res)) {
            set_error(error, "%s is set twice", res);
            return;
        }
        if (++st->count > SID_PROFILE_MAX_SETTINGS) {
            set_error(error, "too many settings");
            return;
        }
        g_hash_table_add(st->named, g_strdup(res));
        g_string_append_printf(st->values, "%s%s=%d", st->values->len ? ";" : "", res, v);
        return;
    }
    set_error(error, "unknown element <%s>", element);
}

static void on_end(GMarkupParseContext *ctx, const char *element,
                   gpointer data, GError **error)
{
    parse_state_t *st = data;

    if (st->text_target != NULL && st->depth == 2) {
        char *t = clean_text(st->text->str);
        char **slot = (st->text_target[0] == 'n') ? &st->p->name
                    : (st->text_target[0] == 'c') ? &st->p->chip : &st->p->description;

        if (*slot != NULL) {
            set_error(error, "<%s> is given twice", st->text_target);
            g_free(t);
            return;
        }
        *slot = t;
        st->text_target = NULL;
    }
    st->depth--;
}

static void on_text(GMarkupParseContext *ctx, const char *text, gsize len,
                    gpointer data, GError **error)
{
    parse_state_t *st = data;

    if (st->text_target != NULL) {
        g_string_append_len(st->text, text, (gssize)len);
        return;
    }
    /* only white space between elements */
    while (len-- > 0) {
        if (!g_ascii_isspace(*text++)) {
            set_error(error, "unexpected text in the profile");
            return;
        }
    }
}

void sid_profile_file_free(sid_profile_file_t *profile)
{
    if (profile != NULL) {
        g_free(profile->name);
        g_free(profile->chip);
        g_free(profile->description);
        g_free(profile->release);
        g_free(profile->values);
        g_free(profile);
    }
}

/** \brief  A profile as file text (XML)
 *
 * \param[in]   profile     name, level and values are needed; chip,
 *                          description and release are written if set
 *
 * \return  the text (g_free() it); sid_profile_file_parse() reads it back
 */
char *sid_profile_file_to_xml(const sid_profile_file_t *profile)
{
    GString *s = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                              "<!-- VICE (vice-gsync) reSIDfp 6581 chip profile: Settings > Audio > SID\n"
                              "     (or the VSID SID panel), \"6581 profile\", Import... -->\n");
    gchar **pairs;
    char *t;
    int i;

    g_string_append_printf(s, "<vice-sid-profile level=\"%d\"", profile->level);
    if (profile->release != NULL) {
        t = g_markup_escape_text(profile->release, -1);
        g_string_append_printf(s, " release=\"%s\"", t);
        g_free(t);
    }
    g_string_append(s, ">\n");
    t = g_markup_escape_text(profile->name, -1);
    g_string_append_printf(s, "  <name>%s</name>\n", t);
    g_free(t);
    if (profile->chip != NULL && profile->chip[0] != '\0') {
        t = g_markup_escape_text(profile->chip, -1);
        g_string_append_printf(s, "  <chip>%s</chip>\n", t);
        g_free(t);
    }
    if (profile->description != NULL && profile->description[0] != '\0') {
        t = g_markup_escape_text(profile->description, -1);
        g_string_append_printf(s, "  <description>%s</description>\n", t);
        g_free(t);
    }
    pairs = g_strsplit(profile->values != NULL ? profile->values : "", ";", -1);
    for (i = 0; pairs[i] != NULL; i++) {
        char *eq = strchr(pairs[i], '=');

        if (eq != NULL) {
            *eq = '\0';
            t = g_markup_escape_text(pairs[i], -1);
            g_string_append_printf(s, "  <setting resource=\"%s\" value=\"%s\"/>\n", t, eq + 1);
            g_free(t);
        }
    }
    g_strfreev(pairs);
    g_string_append(s, "</vice-sid-profile>\n");
    return g_string_free(s, FALSE);
}

/** \brief  Parse and check a profile
 *
 * \param[in]   text        file contents (UTF-8, a BOM is skipped)
 * \param[in]   len         length of \a text
 * \param[in]   allowed     NULL-terminated list of resources a profile may set
 * \param[in]   build_level this build's SID_PROFILE_LEVEL
 * \param[out]  error       why the file was refused (g_free() it), or NULL
 *
 * \return  the profile (sid_profile_file_free() it) or NULL
 */
sid_profile_file_t *sid_profile_file_parse(const char *text,
                                           gsize len,
                                           const char * const *allowed,
                                           int build_level,
                                           char **error)
{
    static const GMarkupParser parser = { on_start, on_end, on_text, NULL, NULL };
    parse_state_t st;
    GMarkupParseContext *ctx;
    GError *err = NULL;
    gboolean ok;
    const char *msg = NULL;

    *error = NULL;
    if (len > SID_PROFILE_MAX_FILE) {
        *error = g_strdup("the file is too large for a SID profile");
        return NULL;
    }
    if (len >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0) {
        text += 3;
        len -= 3;
    }
    if (!g_utf8_validate(text, (gssize)len, NULL)) {
        *error = g_strdup("the file is not UTF-8 text");
        return NULL;
    }

    memset(&st, 0, sizeof st);
    st.p = g_new0(sid_profile_file_t, 1);
    st.allowed = allowed;
    st.build_level = build_level;
    st.text = g_string_new(NULL);
    st.values = g_string_new(NULL);
    st.named = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

    ctx = g_markup_parse_context_new(&parser, 0, &st, NULL);
    ok = g_markup_parse_context_parse(ctx, text, (gssize)len, &err)
         && g_markup_parse_context_end_parse(ctx, &err);
    g_markup_parse_context_free(ctx);

    if (!ok) {
        *error = g_strdup(err != NULL ? err->message : "the file could not be read");
    } else if (!st.seen_root) {
        msg = "not a VICE SID profile";
    } else if (st.p->name == NULL || st.p->name[0] == '\0') {
        msg = "the profile has no <name>";
    } else if (g_utf8_strlen(st.p->name, -1) > SID_PROFILE_MAX_NAME) {
        msg = "the profile name is too long";
    } else if (st.count == 0) {
        msg = "the profile has no settings";
    }
    if (msg != NULL) {
        *error = g_strdup(msg);
    }
    if (err != NULL) {
        g_error_free(err);
    }
    g_string_free(st.text, TRUE);
    g_hash_table_destroy(st.named);
    if (*error != NULL) {
        g_string_free(st.values, TRUE);
        sid_profile_file_free(st.p);
        return NULL;
    }
    st.p->values = g_string_free(st.values, FALSE);
    return st.p;
}

/** \brief  Read and parse a profile file
 *
 * \param[in]   path        file name (UTF-8, as GTK's file chooser gives it)
 *
 * The other parameters and the return value: see sid_profile_file_parse().
 */
sid_profile_file_t *sid_profile_file_load(const char *path,
                                          const char * const *allowed,
                                          int build_level,
                                          char **error)
{
    GStatBuf sb;
    char *text = NULL;
    gsize len = 0;
    GError *err = NULL;
    sid_profile_file_t *p;

    *error = NULL;
    if (g_stat(path, &sb) != 0) {
        *error = g_strdup("the file was not found");
        return NULL;
    }
    if (sb.st_size > SID_PROFILE_MAX_FILE) {
        *error = g_strdup("the file is too large for a SID profile");
        return NULL;
    }
    if (!g_file_get_contents(path, &text, &len, &err)) {
        *error = g_strdup(err->message);
        g_error_free(err);
        return NULL;
    }
    p = sid_profile_file_parse(text, len, allowed, build_level, error);
    g_free(text);
    return p;
}
