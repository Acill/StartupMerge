#include "startup_parser.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dos/dos.h>
#include <dos/dosextens.h>
#include <proto/dos.h>
#include <proto/exec.h>

#define COPY_BUF_SIZE 4096
#define LINE_BUF_SIZE 1024

/* ------------------------------------------------------------------------- */
/* String helpers                                                            */
/* ------------------------------------------------------------------------- */

static int sm_stricmp(const char *a, const char *b)
{
    unsigned char ca, cb;
    while (*a && *b) {
        ca = (unsigned char)tolower((unsigned char)*a);
        cb = (unsigned char)tolower((unsigned char)*b);
        if (ca != cb) {
            return (int)ca - (int)cb;
        }
        a++;
        b++;
    }
    return (int)(unsigned char)tolower((unsigned char)*a) -
           (int)(unsigned char)tolower((unsigned char)*b);
}

static int sm_strnicmp(const char *a, const char *b, size_t n)
{
    unsigned char ca, cb;
    size_t i = 0;
    while (i < n && *a && *b) {
        ca = (unsigned char)tolower((unsigned char)*a);
        cb = (unsigned char)tolower((unsigned char)*b);
        if (ca != cb) {
            return (int)ca - (int)cb;
        }
        a++;
        b++;
        i++;
    }
    if (i == n) {
        return 0;
    }
    return (int)(unsigned char)tolower((unsigned char)*a) -
           (int)(unsigned char)tolower((unsigned char)*b);
}

static const char *sm_stristr(const char *haystack, const char *needle)
{
    size_t nlen;
    if (!*needle) {
        return haystack;
    }
    nlen = strlen(needle);
    while (*haystack) {
        if (sm_strnicmp(haystack, needle, nlen) == 0) {
            return haystack;
        }
        haystack++;
    }
    return NULL;
}

static char *sm_strdup(const char *s)
{
    size_t len = strlen(s);
    char *copy = (char *)malloc(len + 1);
    if (copy) {
        memcpy(copy, s, len + 1);
    }
    return copy;
}

static const char *skip_ws(const char *p)
{
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    return p;
}

static void trim_line_end(char *line)
{
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' ||
                       line[len - 1] == ' '  || line[len - 1] == '\t')) {
        line[--len] = '\0';
    }
}

static BOOL is_blank_or_comment(const char *line)
{
    const char *p = skip_ws(line);
    return (*p == '\0' || *p == ';');
}

/* Check if trimmed line starts with keyword followed by whitespace/EOL/; */
static BOOL starts_with_kw(const char *trimmed, const char *kw)
{
    size_t len = strlen(kw);
    if (sm_strnicmp(trimmed, kw, len) != 0) {
        return FALSE;
    }
    return (trimmed[len] == '\0' || trimmed[len] == ' ' ||
            trimmed[len] == '\t' || trimmed[len] == ';');
}

/* Extract base command name (e.g., "C:SetPatch" -> "SetPatch") */
static void extract_base_cmd(const char *line, char *out, int out_size)
{
    const char *p = skip_ws(line);
    char tok[128];
    int i = 0;
    const char *slash, *colon, *base;

    while (*p && *p != ' ' && *p != '\t' && *p != ';' && i < (int)sizeof(tok) - 1) {
        tok[i++] = *p++;
    }
    tok[i] = '\0';

    /* Handle >NIL: redirection if someone wrote "Run>NIL:" or similar */
    {
        char *gt = strchr(tok, '>');
        if (gt) {
            *gt = '\0';
        }
    }

    slash = strrchr(tok, '/');
    colon = strrchr(tok, ':');
    base = tok;
    if (slash && (!colon || slash > colon)) {
        base = slash + 1;
    } else if (colon) {
        base = colon + 1;
    }

    strncpy(out, base, (size_t)out_size - 1);
    out[out_size - 1] = '\0';
}

static BOOL is_vol_boundary_char(char c)
{
    return !(isalnum((unsigned char)c) || c == '_' || c == '.' || c == '-');
}

static char *rewrite_volume_refs_in_text(const char *src_text, const char *old_vol)
{
    size_t old_len;
    size_t src_len;
    size_t out_cap;
    char *out_text;
    const char *p;
    size_t o = 0;

    if (!src_text) {
        return NULL;
    }
    if (!old_vol || !*old_vol) {
        return sm_strdup(src_text);
    }

    old_len = strlen(old_vol);
    src_len = strlen(src_text);
    out_cap = src_len + 512;
    out_text = (char *)malloc(out_cap);
    if (!out_text) {
        return NULL;
    }

    p = src_text;
    while (*p) {
        if (o + 16 >= out_cap) {
            size_t new_cap = out_cap * 2 + 128;
            char *nb = (char *)realloc(out_text, new_cap);
            if (!nb) {
                free(out_text);
                return NULL;
            }
            out_text = nb;
            out_cap = new_cap;
        }

        if (sm_strnicmp(p, old_vol, old_len) == 0 &&
            p[old_len] == ':' &&
            (p == src_text || is_vol_boundary_char(*(p - 1)))) {
            memcpy(out_text + o, "SYS:", 4);
            o += 4;
            p += old_len + 1;
        } else {
            out_text[o++] = *p++;
        }
    }
    out_text[o] = '\0';
    return out_text;
}

/* ------------------------------------------------------------------------- */
/* AmigaDOS File & Path Utilities                                            */
/* ------------------------------------------------------------------------- */

BOOL sm_file_exists(const char *path)
{
    BPTR lock;
    if (!path || !*path) {
        return FALSE;
    }
    lock = Lock((CONST_STRPTR)path, ACCESS_READ);
    if (lock) {
        UnLock(lock);
        return TRUE;
    }
    return FALSE;
}

BOOL sm_join_path(const char *dir, const char *file, char *out, int out_size)
{
    if (!dir || !file || !out || out_size <= 0) {
        return FALSE;
    }
    strncpy(out, dir, (size_t)out_size - 1);
    out[out_size - 1] = '\0';
    return AddPart((STRPTR)out, (CONST_STRPTR)file, (ULONG)out_size) ? TRUE : FALSE;
}

BOOL sm_ensure_dir(const char *dir_path, char *err_buf, int err_size)
{
    char clean[SM_MAX_PATH];
    size_t len;
    BPTR lock;

    if (!dir_path || !*dir_path) {
        snprintf(err_buf, (size_t)err_size, "Empty directory path.");
        return FALSE;
    }

    strncpy(clean, dir_path, sizeof(clean) - 1);
    clean[sizeof(clean) - 1] = '\0';
    len = strlen(clean);
    while (len > 1 && clean[len - 1] == '/') {
        clean[--len] = '\0';
    }

    lock = Lock((CONST_STRPTR)clean, ACCESS_READ);
    if (lock) {
        UnLock(lock);
        return TRUE;
    }

    lock = CreateDir((CONST_STRPTR)clean);
    if (lock) {
        UnLock(lock);
        return TRUE;
    }

    snprintf(err_buf, (size_t)err_size,
             "Could not create directory:\n%s\n(DOS error %ld)",
             clean, (long)IoErr());
    return FALSE;
}

static LONG get_file_size_dos(BPTR fh)
{
    LONG size;
    Seek(fh, 0, OFFSET_END);
    size = Seek(fh, 0, OFFSET_BEGINNING);
    return size;
}

BOOL sm_copy_file_verified(const char *src, const char *dst, LONG *out_bytes,
                           char *err_buf, int err_size)
{
    BPTR fh_src = 0;
    BPTR fh_dst = 0;
    UBYTE *buf = NULL;
    LONG src_size = 0;
    LONG total_written = 0;
    LONG nread, nwritten;
    LONG dst_size = 0;
    BOOL ok = FALSE;

    if (out_bytes) {
        *out_bytes = 0;
    }

    fh_src = Open((CONST_STRPTR)src, MODE_OLDFILE);
    if (!fh_src) {
        snprintf(err_buf, (size_t)err_size,
                 "Cannot open source file:\n%s\n(DOS error %ld)",
                 src, (long)IoErr());
        return FALSE;
    }

    src_size = get_file_size_dos(fh_src);
    if (src_size < 0) {
        snprintf(err_buf, (size_t)err_size,
                 "Cannot determine size of:\n%s", src);
        Close(fh_src);
        return FALSE;
    }

    fh_dst = Open((CONST_STRPTR)dst, MODE_NEWFILE);
    if (!fh_dst) {
        snprintf(err_buf, (size_t)err_size,
                 "Cannot create destination file:\n%s\n(DOS error %ld)",
                 dst, (long)IoErr());
        Close(fh_src);
        return FALSE;
    }

    buf = (UBYTE *)malloc(COPY_BUF_SIZE);
    if (!buf) {
        snprintf(err_buf, (size_t)err_size, "Out of memory during file copy.");
        Close(fh_dst);
        Close(fh_src);
        DeleteFile((CONST_STRPTR)dst);
        return FALSE;
    }

    while ((nread = Read(fh_src, buf, COPY_BUF_SIZE)) > 0) {
        nwritten = Write(fh_dst, buf, nread);
        if (nwritten != nread) {
            snprintf(err_buf, (size_t)err_size,
                     "Write error copying to:\n%s\n(DOS error %ld)",
                     dst, (long)IoErr());
            goto cleanup;
        }
        total_written += nwritten;
    }

    if (nread < 0) {
        snprintf(err_buf, (size_t)err_size,
                 "Read error reading from:\n%s\n(DOS error %ld)",
                 src, (long)IoErr());
        goto cleanup;
    }

    Close(fh_dst);
    fh_dst = 0;
    Close(fh_src);
    fh_src = 0;

    /* Verify destination byte count on disk */
    fh_dst = Open((CONST_STRPTR)dst, MODE_OLDFILE);
    if (!fh_dst) {
        snprintf(err_buf, (size_t)err_size,
                 "Verification failed: cannot reopen %s", dst);
        goto cleanup;
    }
    dst_size = get_file_size_dos(fh_dst);
    Close(fh_dst);
    fh_dst = 0;

    if (total_written != src_size || dst_size != src_size) {
        snprintf(err_buf, (size_t)err_size,
                 "Byte-count mismatch for %s (src=%ld, wrote=%ld, dst=%ld).",
                 dst, (long)src_size, (long)total_written, (long)dst_size);
        DeleteFile((CONST_STRPTR)dst);
        goto cleanup;
    }

    if (out_bytes) {
        *out_bytes = dst_size;
    }
    ok = TRUE;

cleanup:
    if (buf) {
        free(buf);
    }
    if (fh_dst) {
        Close(fh_dst);
        if (!ok) {
            DeleteFile((CONST_STRPTR)dst);
        }
    }
    if (fh_src) {
        Close(fh_src);
    }
    return ok;
}

/* ------------------------------------------------------------------------- */
/* Step 1: Backup S: files                                                   */
/* ------------------------------------------------------------------------- */

BOOL sm_backup_s_files(const char *backup_dir, char *summary_buf, int summary_size,
                       char *err_buf, int err_size)
{
    char dst[SM_MAX_PATH];
    LONG bytes_ss = 0, bytes_us = 0, bytes_sh = 0;
    BOOL has_us = FALSE, has_sh = FALSE;

    if (!sm_ensure_dir(backup_dir, err_buf, err_size)) {
        return FALSE;
    }

    /* S:Startup-Sequence (required) */
    if (!sm_join_path(backup_dir, "Startup-Sequence", dst, sizeof(dst))) {
        snprintf(err_buf, (size_t)err_size, "Invalid backup path.");
        return FALSE;
    }
    if (!sm_copy_file_verified("S:Startup-Sequence", dst, &bytes_ss, err_buf, err_size)) {
        return FALSE;
    }

    /* S:User-Startup (optional, copy if present) */
    if (sm_file_exists("S:User-Startup")) {
        if (!sm_join_path(backup_dir, "User-Startup", dst, sizeof(dst))) {
            snprintf(err_buf, (size_t)err_size, "Invalid backup path.");
            return FALSE;
        }
        if (!sm_copy_file_verified("S:User-Startup", dst, &bytes_us, err_buf, err_size)) {
            return FALSE;
        }
        has_us = TRUE;
    }

    /* S:Shell-Startup (optional, copy if present) */
    if (sm_file_exists("S:Shell-Startup")) {
        if (!sm_join_path(backup_dir, "Shell-Startup", dst, sizeof(dst))) {
            snprintf(err_buf, (size_t)err_size, "Invalid backup path.");
            return FALSE;
        }
        if (!sm_copy_file_verified("S:Shell-Startup", dst, &bytes_sh, err_buf, err_size)) {
            return FALSE;
        }
        has_sh = TRUE;
    }

    snprintf(summary_buf, (size_t)summary_size,
             "Verified backup in %s:\n"
             "- Startup-Sequence: %ld bytes\n"
             "- User-Startup: %s%s\n"
             "- Shell-Startup: %s%s",
             backup_dir,
             (long)bytes_ss,
             has_us ? "backed up (" : "not present (skipped)",
             has_us ? "verified)" : "",
             has_sh ? "backed up (" : "not present (skipped)",
             has_sh ? "verified)" : "");

    if (has_us || has_sh) {
        char us_str[48], sh_str[48];
        if (has_us) {
            snprintf(us_str, sizeof(us_str), "%ld bytes verified", (long)bytes_us);
        } else {
            snprintf(us_str, sizeof(us_str), "not present (skipped)");
        }
        if (has_sh) {
            snprintf(sh_str, sizeof(sh_str), "%ld bytes verified", (long)bytes_sh);
        } else {
            snprintf(sh_str, sizeof(sh_str), "not present (skipped)");
        }
        snprintf(summary_buf, (size_t)summary_size,
                 "Verified backup in %s:\n"
                 "  Startup-Sequence : %ld bytes verified\n"
                 "  User-Startup     : %s\n"
                 "  Shell-Startup    : %s",
                 backup_dir, (long)bytes_ss, us_str, sh_str);
    }

    /* Record original SYS: volume name to volume.txt */
    {
        char vol_name[SM_MAX_PATH];
        char vol_file[SM_MAX_PATH];
        if (sm_get_sys_volume_name(vol_name, sizeof(vol_name))) {
            if (sm_join_path(backup_dir, "volume.txt", vol_file, sizeof(vol_file))) {
                FILE *vf = fopen(vol_file, "w");
                if (vf) {
                    fprintf(vf, "%s\n", vol_name);
                    fclose(vf);
                }
            }
        }
    }

    return TRUE;
}

/* ------------------------------------------------------------------------- */
/* Step 2: Script Parsing, Normalization, Categorization & Diff              */
/* ------------------------------------------------------------------------- */

typedef struct {
    char *full_text;
    char *norm_text;
    BOOL  is_if_block;
} ParsedBlock;

typedef struct {
    ParsedBlock *blocks;
    int          count;
    int          capacity;
} ParsedScript;

static void parsed_script_init(ParsedScript *ps)
{
    ps->blocks = NULL;
    ps->count = 0;
    ps->capacity = 0;
}

static void parsed_script_free(ParsedScript *ps)
{
    int i;
    if (ps->blocks) {
        for (i = 0; i < ps->count; i++) {
            free(ps->blocks[i].full_text);
            free(ps->blocks[i].norm_text);
        }
        free(ps->blocks);
    }
    ps->blocks = NULL;
    ps->count = 0;
    ps->capacity = 0;
}

/* Normalize a multi-line or single-line block for whitespace/comment-insensitive diff */
static char *normalize_block_text(const char *text)
{
    size_t len = strlen(text);
    char *out = (char *)malloc(len + 2);
    size_t o = 0;
    const char *p = text;

    if (!out) {
        return NULL;
    }

    while (*p) {
        char line[LINE_BUF_SIZE];
        int li = 0;
        const char *lp;
        BOOL in_quote = FALSE;
        BOOL prev_space = FALSE;
        size_t line_start_o;

        while (*p && *p != '\n' && li < LINE_BUF_SIZE - 1) {
            if (*p != '\r') {
                line[li++] = *p;
            }
            p++;
        }
        line[li] = '\0';
        if (*p == '\n') {
            p++;
        }

        lp = skip_ws(line);
        if (*lp == '\0' || *lp == ';') {
            continue;
        }

        if (o > 0) {
            out[o++] = '\n';
        }
        line_start_o = o;

        while (*lp) {
            char c = *lp;
            if (c == '"') {
                in_quote = !in_quote;
                out[o++] = c;
                prev_space = FALSE;
            } else if (!in_quote && c == ';') {
                /* Strip trailing inline comment */
                break;
            } else if (!in_quote && (c == ' ' || c == '\t')) {
                if (!prev_space) {
                    out[o++] = ' ';
                    prev_space = TRUE;
                }
            } else {
                out[o++] = (char)tolower((unsigned char)c);
                prev_space = FALSE;
            }
            lp++;
        }

        while (o > line_start_o && out[o - 1] == ' ') {
            o--;
        }
    }

    out[o] = '\0';
    return out;
}

static BOOL parsed_script_add(ParsedScript *ps, const char *full_text, BOOL is_if_block)
{
    char *norm;
    if (!full_text || !*full_text) {
        return TRUE;
    }

    norm = normalize_block_text(full_text);
    if (!norm) {
        return FALSE;
    }
    if (norm[0] == '\0') {
        free(norm);
        return TRUE;
    }

    if (ps->count >= ps->capacity) {
        int new_cap = (ps->capacity == 0) ? 64 : ps->capacity * 2;
        ParsedBlock *nb = (ParsedBlock *)realloc(ps->blocks,
                                                 (size_t)new_cap * sizeof(ParsedBlock));
        if (!nb) {
            free(norm);
            return FALSE;
        }
        ps->blocks = nb;
        ps->capacity = new_cap;
    }

    ps->blocks[ps->count].full_text = sm_strdup(full_text);
    ps->blocks[ps->count].norm_text = norm;
    ps->blocks[ps->count].is_if_block = is_if_block;
    if (!ps->blocks[ps->count].full_text) {
        free(norm);
        return FALSE;
    }
    ps->count++;
    return TRUE;
}

static BOOL parse_script_file(const char *path, ParsedScript *ps)
{
    FILE *fp;
    char line[LINE_BUF_SIZE];
    int if_depth = 0;
    char *block_buf = NULL;
    size_t block_len = 0;
    size_t block_cap = 0;

    parsed_script_init(ps);

    fp = fopen(path, "r");
    if (!fp) {
        return FALSE;
    }

    while (fgets(line, sizeof(line), fp) != NULL) {
        const char *trimmed;
        size_t l_len;

        trim_line_end(line);
        trimmed = skip_ws(line);

        if (if_depth == 0) {
            if (is_blank_or_comment(line)) {
                continue;
            }
            if (starts_with_kw(trimmed, "If")) {
                if_depth = 1;
                l_len = strlen(line);
                block_cap = l_len + 256;
                block_buf = (char *)malloc(block_cap);
                if (!block_buf) {
                    fclose(fp);
                    return FALSE;
                }
                memcpy(block_buf, line, l_len);
                block_buf[l_len] = '\0';
                block_len = l_len;
            } else {
                if (!parsed_script_add(ps, line, FALSE)) {
                    fclose(fp);
                    return FALSE;
                }
            }
        } else {
            /* Inside an If/EndIf block: keep everything together */
            l_len = strlen(line);
            if (block_len + l_len + 2 > block_cap) {
                size_t new_cap = (block_cap + l_len + 256) * 2;
                char *nb = (char *)realloc(block_buf, new_cap);
                if (!nb) {
                    free(block_buf);
                    fclose(fp);
                    return FALSE;
                }
                block_buf = nb;
                block_cap = new_cap;
            }
            block_buf[block_len++] = '\n';
            memcpy(block_buf + block_len, line, l_len);
            block_len += l_len;
            block_buf[block_len] = '\0';

            if (starts_with_kw(trimmed, "If")) {
                if_depth++;
            } else if (starts_with_kw(trimmed, "EndIf")) {
                if_depth--;
                if (if_depth <= 0) {
                    if_depth = 0;
                    if (!parsed_script_add(ps, block_buf, TRUE)) {
                        free(block_buf);
                        fclose(fp);
                        return FALSE;
                    }
                    free(block_buf);
                    block_buf = NULL;
                    block_len = 0;
                    block_cap = 0;
                }
            }
        }
    }

    if (if_depth > 0 && block_buf) {
        parsed_script_add(ps, block_buf, TRUE);
        free(block_buf);
    }

    fclose(fp);
    return TRUE;
}

static BOOL check_os_conflict(const char *full_text, char *reason_out, int reason_size)
{
    static const char * const conflict_cmds[] = {
        "SetPatch",
        "LoadModule",
        "AddBuffers",
        "BindDrivers",
        NULL
    };
    const char *p = full_text;

    while (*p) {
        char line[LINE_BUF_SIZE];
        char cmd[128];
        int li = 0;
        int i;

        while (*p && *p != '\n' && li < LINE_BUF_SIZE - 1) {
            line[li++] = *p++;
        }
        line[li] = '\0';
        if (*p == '\n') {
            p++;
        }

        if (is_blank_or_comment(line)) {
            continue;
        }

        extract_base_cmd(line, cmd, sizeof(cmd));
        for (i = 0; conflict_cmds[i] != NULL; i++) {
            if (sm_stricmp(cmd, conflict_cmds[i]) == 0) {
                snprintf(reason_out, (size_t)reason_size,
                         "Core OS conflict: %s", conflict_cmds[i]);
                return TRUE;
            }
        }
    }
    return FALSE;
}

static SMCategory classify_block(const char *full_text, BOOL is_if_block)
{
    char cmd[128];
    static const char * const hw_keywords[] = {
        "mufastzero", "mufastrom", "muprotectmodules", "muguardianangel",
        "mumove4k", "mmu", "cpu", "blazewcp", "fblit", "ftext",
        "cardpatch", "cardreset", "cybergraphx", "picasso96", "p96",
        "poseidon", "roadshow", "idefix", "loadide", "fastata",
        "acatune", "vampire", "saga", "040", "060", "1260", NULL
    };
    static const char * const patch_keywords[] = {
        "mcp", "magicmenu", "birdie", "visualprefs", "fullpalette",
        "powericons", "deficons", "toolsdaemon", "kingcon", "patchcontrol",
        "newicons", "scalos", "dopus", "fkey", "clicktofront", "blanker",
        "exchange", "reqattack", "asyncwb", "rawbinfo", "titleshadow",
        "swazinfo", "executive", "stackattack", "wbstartup", "commodities",
        "patch", "bestclassicwb", "classicwb", NULL
    };
    int i;

    if (is_if_block) {
        return SM_CAT_IF_BLOCK;
    }

    extract_base_cmd(full_text, cmd, sizeof(cmd));
    if (sm_stricmp(cmd, "Assign") == 0) {
        return SM_CAT_ASSIGN;
    }
    if (sm_stricmp(cmd, "Path") == 0) {
        return SM_CAT_PATH;
    }

    for (i = 0; hw_keywords[i] != NULL; i++) {
        if (sm_stristr(full_text, hw_keywords[i]) != NULL) {
            return SM_CAT_HARDWARE_MMU;
        }
    }

    for (i = 0; patch_keywords[i] != NULL; i++) {
        if (sm_stristr(full_text, patch_keywords[i]) != NULL) {
            return SM_CAT_PATCH_COMMODITY;
        }
    }

    if (sm_stricmp(cmd, "Run") == 0) {
        return SM_CAT_PATCH_COMMODITY;
    }

    return SM_CAT_COMMAND;
}

static void make_preview_line(const char *full_text, BOOL is_if_block,
                              BOOL is_conflict, char *out, int out_size)
{
    char first_line[SM_MAX_PREVIEW];
    int i = 0;
    const char *p = skip_ws(full_text);

    while (*p && *p != '\n' && *p != '\r' && i < (int)sizeof(first_line) - 1) {
        first_line[i++] = *p++;
    }
    first_line[i] = '\0';

    if (is_conflict) {
        snprintf(out, (size_t)out_size, "[!OS CONFLICT!] %s%s",
                 first_line, is_if_block ? " ... EndIf" : "");
    } else if (is_if_block) {
        snprintf(out, (size_t)out_size, "%s ... EndIf", first_line);
    } else {
        snprintf(out, (size_t)out_size, "%s", first_line);
    }
}

static BOOL script_contains_norm(const ParsedScript *ps, const char *norm_text)
{
    int i;
    for (i = 0; i < ps->count; i++) {
        if (sm_stricmp(ps->blocks[i].norm_text, norm_text) == 0) {
            return TRUE;
        }
    }
    return FALSE;
}

static void diff_one_target(const char *old_path, const char *new_path,
                            SMTargetFile target, SMDiffList *list)
{
    ParsedScript old_ps, new_ps;
    int i;

    if (!sm_file_exists(old_path)) {
        return;
    }

    if (!parse_script_file(old_path, &old_ps)) {
        return;
    }

    if (sm_file_exists(new_path)) {
        parse_script_file(new_path, &new_ps);
    } else {
        parsed_script_init(&new_ps);
    }

    for (i = 0; i < old_ps.count; i++) {
        char *diff_full;
        char *diff_norm;
        BOOL norm_allocated = FALSE;

        if (list->count >= SM_MAX_ITEMS) {
            break;
        }

        if (sm_stristr(old_ps.blocks[i].full_text, "; --- Added by StartupMerge for legacy volume compatibility ---") != NULL ||
            (old_ps.blocks[i].is_if_block &&
             sm_stristr(old_ps.blocks[i].full_text, "exists") != NULL &&
             sm_stristr(old_ps.blocks[i].full_text, "Assign") != NULL &&
             sm_stristr(old_ps.blocks[i].full_text, "SYS:") != NULL) ||
            (sm_stristr(old_ps.blocks[i].full_text, "Assign") != NULL &&
             sm_stristr(old_ps.blocks[i].full_text, "EXISTS") != NULL &&
             sm_stristr(old_ps.blocks[i].full_text, "SYS:") != NULL)) {
            continue;
        }

        if (list->old_vol_name[0] != '\0') {
            diff_full = rewrite_volume_refs_in_text(old_ps.blocks[i].full_text,
                                                    list->old_vol_name);
            if (!diff_full) {
                diff_full = sm_strdup(old_ps.blocks[i].full_text);
            }
            diff_norm = normalize_block_text(diff_full);
            if (!diff_norm) {
                diff_norm = old_ps.blocks[i].norm_text;
            } else {
                norm_allocated = TRUE;
            }
        } else {
            diff_full = sm_strdup(old_ps.blocks[i].full_text);
            diff_norm = old_ps.blocks[i].norm_text;
        }

        if (!script_contains_norm(&new_ps, diff_norm)) {
            SMDiffItem *item = &list->items[list->count];
            memset(item, 0, sizeof(*item));

            item->target = target;
            item->full_text = diff_full;
            item->norm_text = norm_allocated ? diff_norm : sm_strdup(diff_norm);
            item->category = classify_block(item->full_text,
                                            old_ps.blocks[i].is_if_block);
            item->is_conflict = check_os_conflict(item->full_text,
                                                  item->conflict_reason,
                                                  sizeof(item->conflict_reason));
            item->included = item->is_conflict ? FALSE : TRUE;
            make_preview_line(item->full_text,
                              old_ps.blocks[i].is_if_block,
                              item->is_conflict,
                              item->preview,
                              sizeof(item->preview));

            list->count++;
            if (target == SM_TARGET_STARTUP_SEQ) {
                list->startup_seq_missing++;
            } else {
                list->user_startup_missing++;
            }
        } else {
            free(diff_full);
            if (norm_allocated) {
                free(diff_norm);
            }
        }
    }

    parsed_script_free(&old_ps);
    parsed_script_free(&new_ps);
}

void sm_diff_init(SMDiffList *list)
{
    memset(list, 0, sizeof(*list));
}

void sm_diff_free(SMDiffList *list)
{
    int i;
    for (i = 0; i < list->count; i++) {
        free(list->items[i].full_text);
        free(list->items[i].norm_text);
        list->items[i].full_text = NULL;
        list->items[i].norm_text = NULL;
    }
    list->count = 0;
    list->startup_seq_missing = 0;
    list->user_startup_missing = 0;
}

BOOL sm_scan_and_diff(const char *backup_dir, SMDiffList *list,
                      char *err_buf, int err_size)
{
    char effective_backup_dir[SM_MAX_PATH];
    char old_ss[SM_MAX_PATH];
    char old_us[SM_MAX_PATH];
    char vol_file[SM_MAX_PATH];

    sm_diff_free(list);

    /* Use provided backup_dir, but check fallback if Startup-Sequence is missing */
    strncpy(effective_backup_dir, backup_dir, sizeof(effective_backup_dir) - 1);
    effective_backup_dir[sizeof(effective_backup_dir) - 1] = '\0';

    if (!sm_join_path(effective_backup_dir, "Startup-Sequence", old_ss, sizeof(old_ss)) ||
        !sm_file_exists(old_ss)) {
        /* Fallback check: if SYS:S_Backup was given or not found, try legacy SYS:S_323_Backup */
        char legacy_ss[SM_MAX_PATH];
        if (sm_join_path(SM_LEGACY_BACKUP_DIR, "Startup-Sequence", legacy_ss, sizeof(legacy_ss)) &&
            sm_file_exists(legacy_ss)) {
            strncpy(effective_backup_dir, SM_LEGACY_BACKUP_DIR, sizeof(effective_backup_dir) - 1);
            effective_backup_dir[sizeof(effective_backup_dir) - 1] = '\0';
            sm_join_path(effective_backup_dir, "Startup-Sequence", old_ss, sizeof(old_ss));
        }
    }

    /* Load old volume name from <effective_backup_dir>/volume.txt, fallback to sm_get_sys_volume_name() */
    list->old_vol_name[0] = '\0';
    if (sm_join_path(effective_backup_dir, "volume.txt", vol_file, sizeof(vol_file))) {
        FILE *vf = fopen(vol_file, "r");
        if (vf) {
            if (fgets(list->old_vol_name, sizeof(list->old_vol_name), vf) != NULL) {
                trim_line_end(list->old_vol_name);
            }
            fclose(vf);
        }
    }
    if (list->old_vol_name[0] == '\0') {
        sm_get_sys_volume_name(list->old_vol_name, sizeof(list->old_vol_name));
    }

    if (!sm_join_path(effective_backup_dir, "Startup-Sequence", old_ss, sizeof(old_ss))) {
        snprintf(err_buf, (size_t)err_size, "Invalid backup directory path.");
        return FALSE;
    }
    if (!sm_file_exists(old_ss)) {
        snprintf(err_buf, (size_t)err_size,
                 "Backup Startup-Sequence not found in:\n%s\n\n"
                 "Please run Step 1 first or select the correct backup folder.",
                 backup_dir);
        return FALSE;
    }
    if (!sm_file_exists("S:Startup-Sequence")) {
        snprintf(err_buf, (size_t)err_size,
                 "Current S:Startup-Sequence not found!");
        return FALSE;
    }

    diff_one_target(old_ss, "S:Startup-Sequence", SM_TARGET_STARTUP_SEQ, list);

    if (sm_join_path(effective_backup_dir, "User-Startup", old_us, sizeof(old_us))) {
        diff_one_target(old_us, "S:User-Startup", SM_TARGET_USER_STARTUP, list);
    }

    return TRUE;
}

const char *sm_target_label(SMTargetFile target)
{
    return (target == SM_TARGET_STARTUP_SEQ) ? "Startup-Sequence" : "User-Startup";
}

const char *sm_category_label(SMCategory cat)
{
    switch (cat) {
    case SM_CAT_ASSIGN:          return "[Assign]";
    case SM_CAT_PATH:            return "[Path]";
    case SM_CAT_PATCH_COMMODITY: return "[Patch/Commodity]";
    case SM_CAT_HARDWARE_MMU:    return "[Hardware/MMU]";
    case SM_CAT_IF_BLOCK:        return "[If/EndIf Block]";
    case SM_CAT_COMMAND:
    default:                     return "[Command]";
    }
}

/* ------------------------------------------------------------------------- */
/* Step 3: Safe Migration                                                    */
/* ------------------------------------------------------------------------- */

static BOOL is_loadwb_line(const char *line)
{
    char cmd[128];
    if (is_blank_or_comment(line)) {
        return FALSE;
    }
    extract_base_cmd(line, cmd, sizeof(cmd));
    return (sm_stricmp(cmd, "LoadWB") == 0);
}

static BOOL is_setpatch_line(const char *line)
{
    char cmd[128];
    if (is_blank_or_comment(line)) {
        return FALSE;
    }
    extract_base_cmd(line, cmd, sizeof(cmd));
    return (sm_stricmp(cmd, "SetPatch") == 0);
}

static BOOL migrate_startup_sequence(const SMDiffList *list, int *out_inserted,
                                     BOOL *out_before_loadwb,
                                     char *err_buf, int err_size)
{
    FILE *fp_in = NULL;
    FILE *fp_out = NULL;
    char line[LINE_BUF_SIZE];
    char **lines = NULL;
    int line_count = 0;
    int line_cap = 0;
    int count_to_insert = 0;
    int i;
    BOOL inserted = FALSE;

    *out_inserted = 0;
    *out_before_loadwb = FALSE;

    for (i = 0; i < list->count; i++) {
        if (list->items[i].included && list->items[i].target == SM_TARGET_STARTUP_SEQ) {
            count_to_insert++;
        }
    }
    if (count_to_insert == 0) {
        return TRUE;
    }

    /* Preserve untouched new OS original if not already backed up */
    if (!sm_file_exists("S:Startup-Sequence.33orig")) {
        if (!sm_copy_file_verified("S:Startup-Sequence",
                                   "S:Startup-Sequence.33orig",
                                   NULL, err_buf, err_size)) {
            return FALSE;
        }
    }

    fp_in = fopen("S:Startup-Sequence", "r");
    if (!fp_in) {
        snprintf(err_buf, (size_t)err_size, "Cannot read S:Startup-Sequence.");
        return FALSE;
    }

    while (fgets(line, sizeof(line), fp_in) != NULL) {
        if (line_count >= line_cap) {
            int new_cap = (line_cap == 0) ? 128 : line_cap * 2;
            char **nl = (char **)realloc(lines, (size_t)new_cap * sizeof(char *));
            if (!nl) {
                fclose(fp_in);
                goto oom;
            }
            lines = nl;
            line_cap = new_cap;
        }
        lines[line_count] = sm_strdup(line);
        if (!lines[line_count]) {
            fclose(fp_in);
            goto oom;
        }
        line_count++;
    }
    fclose(fp_in);

    fp_out = fopen("S:Startup-Sequence", "w");
    if (!fp_out) {
        snprintf(err_buf, (size_t)err_size, "Cannot write S:Startup-Sequence.");
        goto fail_lines;
    }

    for (i = 0; i < line_count; i++) {
        if (!inserted && is_loadwb_line(lines[i])) {
            int j;
            fprintf(fp_out, "\n; --- Migrated by StartupMerge ---\n");
            for (j = 0; j < list->count; j++) {
                if (list->items[j].included &&
                    list->items[j].target == SM_TARGET_STARTUP_SEQ) {
                    fprintf(fp_out, "%s\n", list->items[j].full_text);
                    (*out_inserted)++;
                }
            }
            fprintf(fp_out, "; --- End StartupMerge ---\n\n");
            inserted = TRUE;
            *out_before_loadwb = TRUE;
        }
        fputs(lines[i], fp_out);
    }

    if (!inserted) {
        int j;
        fprintf(fp_out, "\n; --- Migrated by StartupMerge ---\n");
        for (j = 0; j < list->count; j++) {
            if (list->items[j].included &&
                list->items[j].target == SM_TARGET_STARTUP_SEQ) {
                fprintf(fp_out, "%s\n", list->items[j].full_text);
                (*out_inserted)++;
            }
        }
        fprintf(fp_out, "; --- End StartupMerge ---\n");
    }

    fclose(fp_out);

    for (i = 0; i < line_count; i++) {
        free(lines[i]);
    }
    free(lines);
    return TRUE;

oom:
    snprintf(err_buf, (size_t)err_size, "Out of memory migrating Startup-Sequence.");
fail_lines:
    if (lines) {
        for (i = 0; i < line_count; i++) {
            free(lines[i]);
        }
        free(lines);
    }
    return FALSE;
}

static BOOL migrate_user_startup(const SMDiffList *list, int *out_appended,
                                 char *err_buf, int err_size)
{
    FILE *fp_out;
    int count_to_append = 0;
    int i;

    *out_appended = 0;

    for (i = 0; i < list->count; i++) {
        if (list->items[i].included && list->items[i].target == SM_TARGET_USER_STARTUP) {
            count_to_append++;
        }
    }
    if (count_to_append == 0) {
        return TRUE;
    }

    /* Preserve untouched new OS original if it exists and is not already backed up */
    if (sm_file_exists("S:User-Startup") && !sm_file_exists("S:User-Startup.33orig")) {
        if (!sm_copy_file_verified("S:User-Startup",
                                   "S:User-Startup.33orig",
                                   NULL, err_buf, err_size)) {
            return FALSE;
        }
    }

    fp_out = fopen("S:User-Startup", "a");
    if (!fp_out) {
        snprintf(err_buf, (size_t)err_size, "Cannot open S:User-Startup for appending.");
        return FALSE;
    }

    fprintf(fp_out, "\n; --- Migrated by StartupMerge ---\n");
    for (i = 0; i < list->count; i++) {
        if (list->items[i].included &&
            list->items[i].target == SM_TARGET_USER_STARTUP) {
            fprintf(fp_out, "%s\n", list->items[i].full_text);
            (*out_appended)++;
        }
    }
    fprintf(fp_out, "; --- End StartupMerge ---\n");

    fclose(fp_out);
    return TRUE;
}

static BOOL is_legacy_compatibility_line(const char *line, const char *old_vol)
{
    char vol_colon[SM_MAX_PATH + 2];
    if (sm_stristr(line, "; --- Added by StartupMerge for legacy volume compatibility ---") != NULL) {
        return TRUE;
    }
    snprintf(vol_colon, sizeof(vol_colon), "%s:", old_vol);
    if (sm_stristr(line, "Assign") != NULL && sm_stristr(line, "EXISTS") != NULL &&
        (sm_stristr(line, vol_colon) != NULL || sm_stristr(line, old_vol) != NULL)) {
        return TRUE;
    }
    if (sm_stristr(line, "Assign") != NULL && sm_stristr(line, "SYS:") != NULL &&
        sm_stristr(line, vol_colon) != NULL) {
        return TRUE;
    }
    if (sm_stristr(line, "if") != NULL && sm_stristr(line, "exists") != NULL &&
        (sm_stristr(line, vol_colon) != NULL || sm_stristr(line, old_vol) != NULL)) {
        return TRUE;
    }
    return FALSE;
}

static BOOL update_file_legacy_assign(const char *path, const char *clean_vol,
                                      BOOL insert_new, BOOL after_setpatch,
                                      char *err_buf, int err_size)
{
    FILE *fp;
    char line[LINE_BUF_SIZE];
    char **lines = NULL;
    int line_count = 0;
    int line_cap = 0;
    char orig_path[SM_MAX_PATH];
    char clean_vol_colon[SM_MAX_PATH + 2];
    BOOL already_has_new = FALSE;
    BOOL modified = FALSE;
    BOOL need_insert;
    int *to_delete = NULL;
    int insert_idx = 0;
    int i;

    snprintf(clean_vol_colon, sizeof(clean_vol_colon), "%s:", clean_vol);

    if (!sm_file_exists(path)) {
        if (after_setpatch) {
            snprintf(err_buf, (size_t)err_size, "Cannot find %s.", path);
            return FALSE;
        }
        if (!insert_new) {
            return TRUE;
        }
        fp = fopen(path, "w");
        if (!fp) {
            snprintf(err_buf, (size_t)err_size, "Cannot create %s.", path);
            return FALSE;
        }
        fprintf(fp, "; --- Added by StartupMerge for legacy volume compatibility ---\n"
                    "Assign >NIL: EXISTS %s:\n"
                    "If WARN\n"
                    "   Assign %s: SYS:\n"
                    "EndIf\n;\n",
                    clean_vol, clean_vol);
        fclose(fp);
        return TRUE;
    }

    /* Preserve untouched new OS original if not already backed up */
    snprintf(orig_path, sizeof(orig_path), "%s.33orig", path);
    if (sm_file_exists(path) && !sm_file_exists(orig_path)) {
        if (!sm_copy_file_verified(path, orig_path, NULL, err_buf, err_size)) {
            return FALSE;
        }
    }

    fp = fopen(path, "r");
    if (!fp) {
        snprintf(err_buf, (size_t)err_size, "Cannot read %s.", path);
        return FALSE;
    }

    while (fgets(line, sizeof(line), fp) != NULL) {
        if (line_count >= line_cap) {
            int new_cap = (line_cap == 0) ? 64 : line_cap * 2;
            char **nl = (char **)realloc(lines, (size_t)new_cap * sizeof(char *));
            if (!nl) {
                fclose(fp);
                goto oom;
            }
            lines = nl;
            line_cap = new_cap;
        }
        lines[line_count] = sm_strdup(line);
        if (!lines[line_count]) {
            fclose(fp);
            goto oom;
        }
        line_count++;
    }
    fclose(fp);

    /* 1. Check if the clean new block is already present */
    for (i = 0; i < line_count; i++) {
        if (sm_stristr(lines[i], "Assign") != NULL &&
            sm_stristr(lines[i], "EXISTS") != NULL &&
            (sm_stristr(lines[i], clean_vol_colon) != NULL ||
             sm_stristr(lines[i], clean_vol) != NULL)) {
            already_has_new = TRUE;
            break;
        }
    }

    /* 2. Remove any old 'If NOT Exists <vol>:' block if present */
    to_delete = (int *)calloc((size_t)line_count + 1, sizeof(int));
    if (!to_delete) {
        goto oom;
    }

    for (i = 0; i < line_count; i++) {
        int start_del = -1;
        int end_del = -1;
        int if_idx = -1;

        if (sm_stristr(lines[i], "; --- Added by StartupMerge for legacy volume compatibility ---") != NULL) {
            int j = i + 1;
            while (j < line_count && is_blank_or_comment(lines[j])) {
                j++;
            }
            if (j < line_count &&
                sm_stristr(lines[j], "if") != NULL &&
                sm_stristr(lines[j], "exists") != NULL) {
                start_del = i;
                if_idx = j;
            }
        } else if (sm_stristr(lines[i], "if") != NULL &&
                   sm_stristr(lines[i], "not") != NULL &&
                   sm_stristr(lines[i], "exists") != NULL &&
                   (sm_stristr(lines[i], clean_vol_colon) != NULL ||
                    sm_stristr(lines[i], clean_vol) != NULL)) {
            start_del = i;
            if_idx = i;
        }

        if (if_idx >= 0) {
            int k;
            int assign_found = 0;
            for (k = if_idx + 1; k < line_count && k <= if_idx + 6; k++) {
                if (sm_stristr(lines[k], "Assign") != NULL &&
                    (sm_stristr(lines[k], clean_vol_colon) != NULL ||
                     sm_stristr(lines[k], clean_vol) != NULL) &&
                    sm_stristr(lines[k], "SYS:") != NULL) {
                    assign_found = 1;
                }
                if (sm_stristr(lines[k], "EndIf") != NULL) {
                    if (assign_found ||
                        sm_stristr(lines[if_idx], clean_vol_colon) != NULL ||
                        sm_stristr(lines[if_idx], clean_vol) != NULL) {
                        end_del = k;
                        if (end_del + 1 < line_count) {
                            const char *trim = skip_ws(lines[end_del + 1]);
                            if (*trim == ';' && (trim[1] == '\0' || trim[1] == '\r' || trim[1] == '\n')) {
                                end_del++;
                            }
                        }
                    }
                    break;
                }
            }
        }

        if (start_del >= 0 && end_del >= start_del) {
            int d;
            for (d = start_del; d <= end_del; d++) {
                to_delete[d] = 1;
            }
            modified = TRUE;
            i = end_del;
        }
    }

    if (modified) {
        int write_pos = 0;
        for (i = 0; i < line_count; i++) {
            if (to_delete[i]) {
                free(lines[i]);
            } else {
                lines[write_pos++] = lines[i];
            }
        }
        line_count = write_pos;
    }
    free(to_delete);
    to_delete = NULL;

    /* 3. Determine if we need to insert the new block */
    need_insert = insert_new && !already_has_new;

    if (!need_insert && !modified) {
        for (i = 0; i < line_count; i++) {
            free(lines[i]);
        }
        free(lines);
        return TRUE;
    }

    /* 4. Find insertion point */
    insert_idx = 0;
    if (need_insert && after_setpatch) {
        for (i = 0; i < line_count; i++) {
            if (is_setpatch_line(lines[i])) {
                insert_idx = i + 1;
                break;
            }
        }
    }

    /* 5. Write out the updated file */
    fp = fopen(path, "w");
    if (!fp) {
        snprintf(err_buf, (size_t)err_size, "Cannot write %s.", path);
        goto fail_lines;
    }

    for (i = 0; i < line_count; i++) {
        if (need_insert && i == insert_idx) {
            fprintf(fp, "; --- Added by StartupMerge for legacy volume compatibility ---\n"
                        "Assign >NIL: EXISTS %s:\n"
                        "If WARN\n"
                        "   Assign %s: SYS:\n"
                        "EndIf\n",
                        clean_vol, clean_vol);
            if (!after_setpatch && line_count > 0) {
                fprintf(fp, ";\n");
            }
        }
        fputs(lines[i], fp);
    }

    if (need_insert && insert_idx >= line_count) {
        fprintf(fp, "; --- Added by StartupMerge for legacy volume compatibility ---\n"
                    "Assign >NIL: EXISTS %s:\n"
                    "If WARN\n"
                    "   Assign %s: SYS:\n"
                    "EndIf\n",
                    clean_vol, clean_vol);
        if (!after_setpatch && line_count > 0) {
            fprintf(fp, ";\n");
        }
    }

    fclose(fp);

    for (i = 0; i < line_count; i++) {
        free(lines[i]);
    }
    free(lines);
    return TRUE;

oom:
    snprintf(err_buf, (size_t)err_size, "Out of memory updating %s.", path);
fail_lines:
    if (to_delete) {
        free(to_delete);
    }
    if (lines) {
        for (i = 0; i < line_count; i++) {
            free(lines[i]);
        }
        free(lines);
    }
    return FALSE;
}

BOOL ensure_legacy_volume_assign(const char *old_vol, char *err_buf, int err_size)
{
    char clean_vol[SM_MAX_PATH];
    char cur_vol[SM_MAX_PATH];
    char *colon;
    BOOL insert_new = TRUE;

    if (!old_vol || !*old_vol) {
        return TRUE;
    }

    strncpy(clean_vol, old_vol, sizeof(clean_vol) - 1);
    clean_vol[sizeof(clean_vol) - 1] = '\0';
    colon = strchr(clean_vol, ':');
    if (colon) {
        *colon = '\0';
    }
    if (!clean_vol[0]) {
        return TRUE;
    }

    if (sm_get_sys_volume_name(cur_vol, sizeof(cur_vol))) {
        if (sm_stricmp(clean_vol, cur_vol) == 0) {
            insert_new = FALSE;
        }
    }

    /* 1. S:Startup-Sequence (near top: after SetPatch or line 1) */
    if (sm_file_exists("S:Startup-Sequence")) {
        if (!update_file_legacy_assign("S:Startup-Sequence", clean_vol,
                                       insert_new, TRUE,
                                       err_buf, err_size)) {
            return FALSE;
        }
    }

    /* 2. S:User-Startup (top: line 1) */
    if (!update_file_legacy_assign("S:User-Startup", clean_vol,
                                   insert_new, FALSE,
                                   err_buf, err_size)) {
        return FALSE;
    }

    return TRUE;
}

BOOL sm_migrate_files(const SMDiffList *list, char *summary_buf, int summary_size,
                      char *err_buf, int err_size)
{
    int ss_count = 0;
    int us_count = 0;
    BOOL before_loadwb = FALSE;

    if (list && list->old_vol_name[0] != '\0') {
        if (!ensure_legacy_volume_assign(list->old_vol_name, err_buf, err_size)) {
            return FALSE;
        }
    }

    if (!migrate_startup_sequence(list, &ss_count, &before_loadwb, err_buf, err_size)) {
        return FALSE;
    }
    if (!migrate_user_startup(list, &us_count, err_buf, err_size)) {
        return FALSE;
    }

    snprintf(summary_buf, (size_t)summary_size,
             "Migration complete! It is now safe to reboot.\n\n"
             "Summary:\n"
             "  Startup-Sequence entries %s: %d\n"
             "  User-Startup entries appended: %d\n\n"
             "Original system files preserved as:\n"
             "  S:Startup-Sequence.33orig\n"
             "  S:User-Startup.33orig (if present)",
             before_loadwb ? "inserted before LoadWB" : "appended",
             ss_count, us_count);

    return TRUE;
}

/* ------------------------------------------------------------------------- */
/* Step 4: System Volume Rename                                              */
/* ------------------------------------------------------------------------- */

BOOL sm_get_sys_volume_name(char *out, int out_size)
{
    BPTR lock;
    char path_buf[SM_MAX_PATH];
    char *colon;

    if (!out || out_size <= 0) {
        return FALSE;
    }
    out[0] = '\0';

    lock = Lock((CONST_STRPTR)"SYS:", ACCESS_READ);
    if (!lock) {
        return FALSE;
    }

    if (!NameFromLock(lock, (STRPTR)path_buf, sizeof(path_buf))) {
        UnLock(lock);
        return FALSE;
    }
    UnLock(lock);

    colon = strchr(path_buf, ':');
    if (colon) {
        *colon = '\0';
    }

    strncpy(out, path_buf, (size_t)out_size - 1);
    out[out_size - 1] = '\0';
    return (out[0] != '\0');
}

static BOOL replace_volume_refs_in_file(const char *path, const char *old_vol,
                                        int *out_replacements,
                                        char *err_buf, int err_size)
{
    FILE *fp_in;
    FILE *fp_out;
    char line[LINE_BUF_SIZE];
    char **lines = NULL;
    int line_count = 0;
    int line_cap = 0;
    int replacements = 0;
    char clean_vol[SM_MAX_PATH];
    char *colon;
    size_t old_len;
    int i;

    *out_replacements = 0;

    if (!old_vol || !*old_vol) {
        return TRUE;
    }

    strncpy(clean_vol, old_vol, sizeof(clean_vol) - 1);
    clean_vol[sizeof(clean_vol) - 1] = '\0';
    colon = strchr(clean_vol, ':');
    if (colon) {
        *colon = '\0';
    }
    if (!clean_vol[0]) {
        return TRUE;
    }
    old_len = strlen(clean_vol);

    if (!sm_file_exists(path)) {
        return TRUE;
    }

    fp_in = fopen(path, "r");
    if (!fp_in) {
        snprintf(err_buf, (size_t)err_size, "Cannot read %s.", path);
        return FALSE;
    }

    while (fgets(line, sizeof(line), fp_in) != NULL) {
        char out_line[LINE_BUF_SIZE * 2];

        if (is_legacy_compatibility_line(line, clean_vol)) {
            strncpy(out_line, line, sizeof(out_line) - 1);
            out_line[sizeof(out_line) - 1] = '\0';
        } else {
            const char *p = line;
            size_t o = 0;

            while (*p && o < sizeof(out_line) - 8) {
                if (sm_strnicmp(p, clean_vol, old_len) == 0 &&
                    p[old_len] == ':' &&
                    (p == line || is_vol_boundary_char(*(p - 1)))) {
                    memcpy(out_line + o, "SYS:", 4);
                    o += 4;
                    p += old_len + 1;
                    replacements++;
                } else {
                    out_line[o++] = *p++;
                }
            }
            out_line[o] = '\0';
        }

        if (line_count >= line_cap) {
            int new_cap = (line_cap == 0) ? 128 : line_cap * 2;
            char **nl = (char **)realloc(lines, (size_t)new_cap * sizeof(char *));
            if (!nl) {
                fclose(fp_in);
                goto oom;
            }
            lines = nl;
            line_cap = new_cap;
        }
        lines[line_count] = sm_strdup(out_line);
        if (!lines[line_count]) {
            fclose(fp_in);
            goto oom;
        }
        line_count++;
    }
    fclose(fp_in);

    if (replacements > 0) {
        char orig_path[SM_MAX_PATH];
        snprintf(orig_path, sizeof(orig_path), "%s.33orig", path);
        if (sm_file_exists(path) && !sm_file_exists(orig_path)) {
            if (!sm_copy_file_verified(path, orig_path, NULL, err_buf, err_size)) {
                goto fail_lines;
            }
        }

        fp_out = fopen(path, "w");
        if (!fp_out) {
            snprintf(err_buf, (size_t)err_size, "Cannot write %s.", path);
            goto fail_lines;
        }
        for (i = 0; i < line_count; i++) {
            fputs(lines[i], fp_out);
        }
        fclose(fp_out);
    }

    for (i = 0; i < line_count; i++) {
        free(lines[i]);
    }
    free(lines);
    *out_replacements = replacements;
    return TRUE;

oom:
    snprintf(err_buf, (size_t)err_size, "Out of memory updating %s.", path);
fail_lines:
    if (lines) {
        for (i = 0; i < line_count; i++) {
            free(lines[i]);
        }
        free(lines);
    }
    return FALSE;
}

BOOL sm_rename_sys_to_workbench(BOOL *out_already_wb,
                                char *summary_buf, int summary_size,
                                char *err_buf, int err_size)
{
    char old_vol[SM_MAX_PATH];
    struct Process *me;
    APTR old_winptr;
    BPTR sys_lock;
    BPTR wb_lock;
    int ss_reps = 0;
    int us_reps = 0;

    if (out_already_wb) {
        *out_already_wb = FALSE;
    }

    if (!sm_get_sys_volume_name(old_vol, sizeof(old_vol))) {
        snprintf(err_buf, (size_t)err_size,
                 "Could not determine current SYS: volume name.");
        return FALSE;
    }

    if (sm_stricmp(old_vol, "Workbench") == 0) {
        if (out_already_wb) {
            *out_already_wb = TRUE;
        }
        ensure_legacy_volume_assign("Workbench", err_buf, err_size);
        snprintf(summary_buf, (size_t)summary_size,
                 "SYS: is already named 'Workbench'. No rename is needed.");
        return TRUE;
    }

    /* Check if "Workbench:" already exists on another device without
     * triggering an AmigaDOS "Please insert volume Workbench" requester. */
    sys_lock = Lock((CONST_STRPTR)"SYS:", ACCESS_READ);
    me = (struct Process *)FindTask(NULL);
    old_winptr = me->pr_WindowPtr;
    me->pr_WindowPtr = (APTR)-1;
    wb_lock = Lock((CONST_STRPTR)"Workbench:", ACCESS_READ);
    me->pr_WindowPtr = old_winptr;

    if (wb_lock) {
        LONG same = LOCK_DIFFERENT;
        if (sys_lock) {
            same = SameLock(sys_lock, wb_lock);
        }
        UnLock(wb_lock);
        if (sys_lock) {
            UnLock(sys_lock);
        }
        if (same != LOCK_SAME) {
            snprintf(err_buf, (size_t)err_size,
                     "Another drive or assign is already named 'Workbench:'!\n\n"
                     "Please rename or unmount that device before renaming SYS:.");
            return FALSE;
        }
    } else if (sys_lock) {
        UnLock(sys_lock);
    }

    /* Update hardcoded <OldVolumeName>: references in S: scripts to SYS: */
    if (!replace_volume_refs_in_file("S:Startup-Sequence", old_vol, &ss_reps,
                                     err_buf, err_size)) {
        return FALSE;
    }
    if (!replace_volume_refs_in_file("S:User-Startup", old_vol, &us_reps,
                                     err_buf, err_size)) {
        return FALSE;
    }

    if (!Relabel((CONST_STRPTR)"SYS:", (CONST_STRPTR)"Workbench")) {
        snprintf(err_buf, (size_t)err_size,
                 "Relabel(\"SYS:\", \"Workbench\") failed (DOS error %ld).",
                 (long)IoErr());
        return FALSE;
    }

    if (!ensure_legacy_volume_assign(old_vol, err_buf, err_size)) {
        return FALSE;
    }

    snprintf(summary_buf, (size_t)summary_size,
             "System volume renamed successfully!\n\n"
             "  Old Volume Name : %s\n"
             "  New Volume Name : Workbench\n\n"
             "Hardcoded '%s:' -> 'SYS:' replacements:\n"
             "  S:Startup-Sequence : %d\n"
             "  S:User-Startup     : %d",
             old_vol, old_vol, ss_reps, us_reps);

    return TRUE;
}
