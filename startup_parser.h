#ifndef STARTUP_PARSER_H
#define STARTUP_PARSER_H

#include <exec/types.h>

#define SM_MAX_PATH     256
#define SM_MAX_PREVIEW  128
#define SM_MAX_ITEMS    256

#define SM_BACKUP_DIR        "SYS:S_Backup"
#define SM_LEGACY_BACKUP_DIR "SYS:S_323_Backup"

typedef enum {
    SM_TARGET_STARTUP_SEQ = 0,
    SM_TARGET_USER_STARTUP
} SMTargetFile;

typedef enum {
    SM_CAT_ASSIGN = 0,
    SM_CAT_PATH,
    SM_CAT_PATCH_COMMODITY,
    SM_CAT_HARDWARE_MMU,
    SM_CAT_IF_BLOCK,
    SM_CAT_COMMAND
} SMCategory;

typedef struct {
    BOOL         included;
    BOOL         is_conflict;
    SMTargetFile target;
    SMCategory   category;
    char         conflict_reason[48];
    char         preview[SM_MAX_PREVIEW];
    char        *full_text;      /* Dynamically allocated full block/line */
    char        *norm_text;      /* Normalized text for diff comparison */
} SMDiffItem;

typedef struct {
    SMDiffItem items[SM_MAX_ITEMS];
    int        count;
    int        startup_seq_missing;
    int        user_startup_missing;
    char       old_vol_name[SM_MAX_PATH];
} SMDiffList;

/* Path & AmigaDOS file utilities */
BOOL sm_file_exists(const char *path);
BOOL sm_ensure_dir(const char *dir_path, char *err_buf, int err_size);
BOOL sm_join_path(const char *dir, const char *file, char *out, int out_size);
BOOL sm_copy_file_verified(const char *src, const char *dst, LONG *out_bytes,
                           char *err_buf, int err_size);

/* Step 1: Backup S: files */
BOOL sm_backup_s_files(const char *backup_dir, char *summary_buf, int summary_size,
                       char *err_buf, int err_size);

/* Step 2: Diff & Review list management */
void sm_diff_init(SMDiffList *list);
void sm_diff_free(SMDiffList *list);
BOOL sm_scan_and_diff(const char *backup_dir, SMDiffList *list,
                      char *err_buf, int err_size);

const char *sm_target_label(SMTargetFile target);
const char *sm_category_label(SMCategory cat);

/* Step 3: Safe Migration */
BOOL ensure_legacy_volume_assign(const char *old_vol, char *err_buf, int err_size);
BOOL sm_migrate_files(const SMDiffList *list, char *summary_buf, int summary_size,
                      char *err_buf, int err_size);

/* Step 4: System Volume Rename */
BOOL sm_get_sys_volume_name(char *out, int out_size);
BOOL sm_rename_sys_to_workbench(BOOL *out_already_wb,
                                char *summary_buf, int summary_size,
                                char *err_buf, int err_size);

#endif /* STARTUP_PARSER_H */
