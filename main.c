#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <clib/alib_protos.h>
#include <dos/dos.h>
#include <exec/exec.h>
#include <intuition/intuition.h>
#include <libraries/asl.h>
#include <libraries/gadtools.h>
#include <libraries/iffparse.h>
#include <libraries/mui.h>
#include <proto/asl.h>
#include <proto/dos.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/muimaster.h>
#include <utility/hooks.h>

#include "startup_parser.h"

/* Kickstart 2.04+ (V36) for AddPart(), ASL, and MUI 3.8 */
long __oslibversion = 36;

struct Library *MUIMasterBase = NULL;
struct Library *AslBase = NULL;

#define DEFAULT_BACKUP_DIR SM_BACKUP_DIR
#define PREVIEW_BUF_SIZE   4096

enum {
    ID_BTN_BACKUP = 1,
    ID_BTN_CHOOSE_DIR,
    ID_BTN_SCAN,
    ID_LIST_SELECT,
    ID_BTN_TOGGLE,
    ID_BTN_SELECT_SAFE,
    ID_BTN_MIGRATE,
    ID_BTN_RENAME_VOL,
    ID_MENU_ABOUT,
    ID_MENU_ABOUTMUI
};

typedef struct {
    char       backup_dir[SM_MAX_PATH];
    char       preview_buf[PREVIEW_BUF_SIZE];
    char       scan_info_buf[128];
    char       vol_label_buf[160];
    SMDiffList diff;

    Object *app;
    Object *win;

    Object *txt_banner;
    Object *txt_backup_dir;
    Object *btn_backup;
    Object *btn_choose_dir;

    Object *btn_scan;
    Object *txt_scan_info;
    Object *lv_diff;
    Object *list_diff;
    Object *btn_toggle;
    Object *btn_select_safe;
    Object *ft_preview;

    Object *btn_migrate;

    Object *txt_sys_vol;
    Object *btn_rename_vol;

    Object *mi_about;
    Object *mi_aboutmui;
    Object *mi_quit;
} AppState;

static AppState g_app;
static struct Hook g_diff_disp_hook;

static void init_hook(struct Hook *h, ULONG (*fn)(struct Hook * __asm("a0"),
                                                  APTR __asm("a2"),
                                                  APTR __asm("a1")))
{
    memset(h, 0, sizeof(*h));
    h->h_Entry = (ULONG (*)())fn;
}

/* Native 68k register-argument MUI List DisplayHook */
static ULONG diff_display_hook(struct Hook *hook __asm("a0"),
                               APTR obj __asm("a2"),
                               APTR msg __asm("a1"))
{
    STRPTR *array = (STRPTR *)obj;
    const SMDiffItem *item = (const SMDiffItem *)msg;

    (void)hook;

    if (item == NULL) {
        array[0] = (STRPTR)"\033bAction";
        array[1] = (STRPTR)"\033bTarget File";
        array[2] = (STRPTR)"\033bCategory";
        array[3] = (STRPTR)"\033bCommand Preview";
        return 0;
    }

    if (item->included) {
        array[0] = (STRPTR)"\033b[Include]";
    } else if (item->is_conflict) {
        array[0] = (STRPTR)"[Skip!]";
    } else {
        array[0] = (STRPTR)"[Skip]";
    }

    array[1] = (STRPTR)sm_target_label(item->target);
    array[2] = (STRPTR)sm_category_label(item->category);
    array[3] = (STRPTR)item->preview;
    return 0;
}

static void show_msg(const char *title, const char *body, const char *gadgets)
{
    MUI_RequestA(g_app.app, g_app.win, 0, (CONST_STRPTR)title,
                 (CONST_STRPTR)gadgets, (CONST_STRPTR)body, NULL);
}

static void refresh_banner_from_disk(void)
{
    char test_ss[SM_MAX_PATH];

    if (sm_join_path(g_app.backup_dir, "Startup-Sequence", test_ss, sizeof(test_ss)) &&
        sm_file_exists(test_ss)) {
        set(g_app.txt_banner, MUIA_Text_Contents,
            (ULONG)"\033bPrevious OS Backup Found!\033n After running your OS update installer (DO NOT REBOOT), click '2. Scan & Compare Previous OS' below.");
    } else {
        set(g_app.txt_banner, MUIA_Text_Contents,
            (ULONG)"\033bReady for Step 1:\033n Click '1. Backup Current S: Files' BEFORE running your AmigaOS update installer.");
    }
}

static void update_preview_panel(void)
{
    LONG active = MUIV_List_Active_Off;
    SMDiffItem *item = NULL;

    get(g_app.list_diff, MUIA_List_Active, &active);
    if (active != MUIV_List_Active_Off && active >= 0 && active < g_app.diff.count) {
        DoMethod(g_app.list_diff, MUIM_List_GetEntry, active, (ULONG)&item);
    }

    if (!item) {
        snprintf(g_app.preview_buf, sizeof(g_app.preview_buf),
                 "Select an entry above to inspect the full command or If/EndIf block.");
    } else if (item->is_conflict) {
        snprintf(g_app.preview_buf, sizeof(g_app.preview_buf),
                 "WARNING: %s\n"
                 "Defaulted to [Skip] because the OS update provides newer versions of core "
                 "system commands (SetPatch, LoadModule, AddBuffers, BindDrivers).\n"
                 "------------------------------------------------------------\n"
                 "%s",
                 item->conflict_reason,
                 item->full_text ? item->full_text : "");
    } else {
        snprintf(g_app.preview_buf, sizeof(g_app.preview_buf),
                 "Target: S:%s   |   Category: %s   |   Status: %s\n"
                 "------------------------------------------------------------\n"
                 "%s",
                 sm_target_label(item->target),
                 sm_category_label(item->category),
                 item->included ? "Include" : "Skip",
                 item->full_text ? item->full_text : "");
    }

    set(g_app.ft_preview, MUIA_Floattext_Text, (ULONG)g_app.preview_buf);
}

static void populate_diff_listview(void)
{
    int i;

    set(g_app.list_diff, MUIA_List_Quiet, TRUE);
    DoMethod(g_app.list_diff, MUIM_List_Clear);

    for (i = 0; i < g_app.diff.count; i++) {
        DoMethod(g_app.list_diff, MUIM_List_InsertSingle,
                 (ULONG)&g_app.diff.items[i], MUIV_List_Insert_Bottom);
    }

    set(g_app.list_diff, MUIA_List_Quiet, FALSE);

    if (g_app.diff.count > 0) {
        set(g_app.list_diff, MUIA_List_Active, 0);
    }

    snprintf(g_app.scan_info_buf, sizeof(g_app.scan_info_buf),
             "Found %d missing item(s): %d Startup-Sequence, %d User-Startup",
             g_app.diff.count,
             g_app.diff.startup_seq_missing,
             g_app.diff.user_startup_missing);
    set(g_app.txt_scan_info, MUIA_Text_Contents, (ULONG)g_app.scan_info_buf);

    update_preview_panel();
}

static void handle_backup(void)
{
    char summary[512];
    char err[512];

    if (!sm_backup_s_files(g_app.backup_dir, summary, sizeof(summary), err, sizeof(err))) {
        show_msg("Backup Failed", err, "*_OK");
        return;
    }

    set(g_app.txt_banner, MUIA_Text_Contents,
        (ULONG)"\033bBackup complete!\033n Now run your AmigaOS update installer. "
               "When finished, DO NOT REBOOT -- return here and click '2. Scan & Compare Previous OS'.");

    show_msg("Step 1: Backup Complete", summary, "*_OK");
}

static void handle_choose_dir(void)
{
    struct FileRequester *req;
    struct Window *intuition_win = NULL;

    if (!AslBase) {
        show_msg("ASL Error", "Could not open asl.library V36+.", "*_OK");
        return;
    }

    get(g_app.win, MUIA_Window_Window, &intuition_win);

    req = (struct FileRequester *)AllocAslRequestTags(
        ASL_FileRequest,
        ASLFR_Window,         (ULONG)intuition_win,
        ASLFR_TitleText,      (ULONG)"Select Backup Folder",
        ASLFR_DrawersOnly,    TRUE,
        ASLFR_InitialDrawer,  (ULONG)g_app.backup_dir,
        TAG_DONE);

    if (!req) {
        show_msg("ASL Error", "Could not allocate ASL folder requester.", "*_OK");
        return;
    }

    if (AslRequest(req, NULL)) {
        if (req->fr_Drawer && req->fr_Drawer[0] != '\0') {
            strncpy(g_app.backup_dir, (const char *)req->fr_Drawer,
                    sizeof(g_app.backup_dir) - 1);
            g_app.backup_dir[sizeof(g_app.backup_dir) - 1] = '\0';
            set(g_app.txt_backup_dir, MUIA_Text_Contents, (ULONG)g_app.backup_dir);
            refresh_banner_from_disk();
        }
    }

    FreeAslRequest(req);
}

static void handle_scan_and_diff(void)
{
    char err[512];

    if (!sm_scan_and_diff(g_app.backup_dir, &g_app.diff, err, sizeof(err))) {
        show_msg("Scan & Diff Error", err, "*_OK");
        return;
    }

    populate_diff_listview();

    if (g_app.diff.count == 0) {
        show_msg("Scan Complete",
                 "No missing entries found between your previous OS backup and S:.\n"
                 "Your current startup files already contain all entries.",
                 "*_OK");
    }
}

static void handle_toggle_selected(void)
{
    LONG active = MUIV_List_Active_Off;

    get(g_app.list_diff, MUIA_List_Active, &active);
    if (active == MUIV_List_Active_Off || active < 0 || active >= g_app.diff.count) {
        return;
    }

    g_app.diff.items[active].included = !g_app.diff.items[active].included;
    DoMethod(g_app.list_diff, MUIM_List_Redraw, active);
    update_preview_panel();
}

static void handle_select_all_safe(void)
{
    int i;
    if (g_app.diff.count == 0) {
        return;
    }

    for (i = 0; i < g_app.diff.count; i++) {
        g_app.diff.items[i].included = g_app.diff.items[i].is_conflict ? FALSE : TRUE;
    }

    DoMethod(g_app.list_diff, MUIM_List_Redraw, MUIV_List_Redraw_All);
    update_preview_panel();
}

static void handle_migrate(void)
{
    int i;
    int selected_count = 0;
    char summary[512];
    char err[512];

    if (g_app.diff.count == 0) {
        show_msg("Nothing to Migrate",
                 "Please run '2. Scan & Diff' first to inspect missing entries.",
                 "*_OK");
        return;
    }

    for (i = 0; i < g_app.diff.count; i++) {
        if (g_app.diff.items[i].included) {
            selected_count++;
        }
    }

    if (selected_count == 0) {
        show_msg("No Entries Selected",
                 "All entries are currently set to [Skip].\n"
                 "Toggle at least one entry to [Include] before migrating.",
                 "*_OK");
        return;
    }

    if (!sm_migrate_files(&g_app.diff, summary, sizeof(summary), err, sizeof(err))) {
        show_msg("Migration Failed", err, "*_OK");
        return;
    }

    set(g_app.txt_banner, MUIA_Text_Contents,
        (ULONG)"\033bMigration complete!\033n Original updated files saved as .33orig. It is now safe to reboot.");

    show_msg("Step 3: Migration Complete", summary, "*_OK");
}

static void refresh_sys_volume_label(void)
{
    char vol_name[SM_MAX_PATH];

    if (sm_get_sys_volume_name(vol_name, sizeof(vol_name))) {
        snprintf(g_app.vol_label_buf, sizeof(g_app.vol_label_buf),
                 "Current System Volume: \033b%s\033n", vol_name);
    } else {
        snprintf(g_app.vol_label_buf, sizeof(g_app.vol_label_buf),
                 "Current System Volume: (unknown)");
    }
    set(g_app.txt_sys_vol, MUIA_Text_Contents, (ULONG)g_app.vol_label_buf);
}

static void handle_rename_sys_volume(void)
{
    BOOL already_wb = FALSE;
    char summary[512];
    char err[512];

    if (!sm_rename_sys_to_workbench(&already_wb, summary, sizeof(summary),
                                    err, sizeof(err))) {
        show_msg("Rename System Volume Failed", err, "*_OK");
        return;
    }

    refresh_sys_volume_label();

    if (already_wb) {
        show_msg("No Rename Needed", summary, "*_OK");
    } else {
        show_msg("Step 4: System Volume Renamed", summary, "*_OK");
    }
}

static Object *build_menustrip(void)
{
    g_app.mi_about = MenuitemObject,
        MUIA_Menuitem_Title, (ULONG)"About StartupMerge...",
    End;
    g_app.mi_aboutmui = MenuitemObject,
        MUIA_Menuitem_Title, (ULONG)"About MUI...",
    End;
    g_app.mi_quit = MenuitemObject,
        MUIA_Menuitem_Title,    (ULONG)"Quit",
        MUIA_Menuitem_Shortcut, (ULONG)"Q",
    End;

    return MenustripObject,
        Child, MenuObject,
            MUIA_Menu_Title, (ULONG)"Project",
            Child, (ULONG)g_app.mi_about,
            Child, (ULONG)g_app.mi_aboutmui,
            Child, MenuitemObject,
                MUIA_Menuitem_Title, NM_BARLABEL,
            End,
            Child, (ULONG)g_app.mi_quit,
        End,
    End;
}

static Object *build_gui(void)
{
    g_app.txt_banner = TextObject,
        TextFrame,
        MUIA_Background,    MUII_TextBack,
        MUIA_Text_Contents, (ULONG)"Checking backup status...",
        MUIA_Text_SetMin,   FALSE,
    End;

    g_app.btn_backup     = SimpleButton("1. Backup Current S: Files");
    g_app.btn_choose_dir = SimpleButton("Change Backup Folder...");
    g_app.txt_backup_dir = TextObject,
        TextFrame,
        MUIA_Background,    MUII_TextBack,
        MUIA_Text_Contents, (ULONG)g_app.backup_dir,
        MUIA_Text_SetMin,   FALSE,
    End;

    g_app.btn_scan = SimpleButton("2. Scan & Compare Previous OS");
    g_app.txt_scan_info = TextObject,
        MUIA_Text_Contents, (ULONG)"Click '2. Scan & Compare' after running the OS update installer.",
        MUIA_Text_SetMin,   FALSE,
    End;

    g_app.list_diff = ListObject,
        InputListFrame,
        MUIA_List_Title,       TRUE,
        MUIA_List_Format,      (ULONG)"BAR,BAR,BAR,",
        MUIA_List_DisplayHook, (ULONG)&g_diff_disp_hook,
        MUIA_List_AutoVisible, TRUE,
    End;

    g_app.lv_diff = ListviewObject,
        MUIA_Listview_List,  (ULONG)g_app.list_diff,
        MUIA_Listview_Input, TRUE,
        MUIA_CycleChain,     1,
        MUIA_Weight,         150,
    End;

    g_app.btn_toggle      = SimpleButton("Toggle Include/Skip");
    g_app.btn_select_safe = SimpleButton("Select All Safe");

    g_app.ft_preview = FloattextObject,
        ReadListFrame,
        MUIA_Floattext_Text, (ULONG)"Select an entry above to inspect the full command or If/EndIf block.",
    End;

    g_app.btn_migrate = SimpleButton("3. Merge Custom Entries");

    g_app.txt_sys_vol = TextObject,
        TextFrame,
        MUIA_Background,    MUII_TextBack,
        MUIA_Text_Contents, (ULONG)"Current System Volume: ...",
        MUIA_Text_SetMin,   FALSE,
    End;
    g_app.btn_rename_vol = SimpleButton("4. Rename System Drive to Workbench");

    return VGroup,
        /* Top Guided Workflow Banner */
        Child, (ULONG)g_app.txt_banner,

        /* Step 1: Pre-Install Backup */
        Child, VGroup,
            GroupFrameT("Step 1: Pre-Install Backup"),
            Child, HGroup,
                Child, (ULONG)g_app.btn_backup,
                Child, Label2("Backup Folder:"),
                Child, (ULONG)g_app.txt_backup_dir,
                Child, (ULONG)g_app.btn_choose_dir,
            End,
        End,

        /* Step 2: Smart Diff & Review */
        Child, VGroup,
            GroupFrameT("Step 2: Smart Diff & Review"),
            Child, HGroup,
                Child, (ULONG)g_app.btn_scan,
                Child, (ULONG)g_app.txt_scan_info,
            End,
            Child, (ULONG)g_app.lv_diff,
            Child, HGroup,
                Child, (ULONG)g_app.btn_toggle,
                Child, (ULONG)g_app.btn_select_safe,
            End,
            Child, ListviewObject,
                MUIA_Listview_List,  (ULONG)g_app.ft_preview,
                MUIA_Listview_Input, FALSE,
                MUIA_Weight,         70,
            End,
        End,

        /* Step 3: Safe Migration */
        Child, HGroup,
            GroupFrameT("Step 3: Safe Migration"),
            Child, (ULONG)g_app.btn_migrate,
        End,

        /* Step 4: System Volume Rename */
        Child, HGroup,
            GroupFrameT("Step 4: System Volume Rename"),
            Child, (ULONG)g_app.txt_sys_vol,
            Child, (ULONG)g_app.btn_rename_vol,
        End,
    End;
}

static void setup_notifications(void)
{
    DoMethod(g_app.win, MUIM_Notify, MUIA_Window_CloseRequest, TRUE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID,
             MUIV_Application_ReturnID_Quit);

    DoMethod(g_app.mi_quit, MUIM_Notify, MUIA_Menuitem_Trigger, MUIV_EveryTime,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID,
             MUIV_Application_ReturnID_Quit);

    DoMethod(g_app.mi_about, MUIM_Notify, MUIA_Menuitem_Trigger, MUIV_EveryTime,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_MENU_ABOUT);

    DoMethod(g_app.mi_aboutmui, MUIM_Notify, MUIA_Menuitem_Trigger, MUIV_EveryTime,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_MENU_ABOUTMUI);

    DoMethod(g_app.btn_backup, MUIM_Notify, MUIA_Pressed, FALSE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_BTN_BACKUP);

    DoMethod(g_app.btn_choose_dir, MUIM_Notify, MUIA_Pressed, FALSE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_BTN_CHOOSE_DIR);

    DoMethod(g_app.btn_scan, MUIM_Notify, MUIA_Pressed, FALSE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_BTN_SCAN);

    DoMethod(g_app.list_diff, MUIM_Notify, MUIA_List_Active, MUIV_EveryTime,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_LIST_SELECT);

    DoMethod(g_app.lv_diff, MUIM_Notify, MUIA_Listview_DoubleClick, TRUE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_BTN_TOGGLE);

    DoMethod(g_app.btn_toggle, MUIM_Notify, MUIA_Pressed, FALSE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_BTN_TOGGLE);

    DoMethod(g_app.btn_select_safe, MUIM_Notify, MUIA_Pressed, FALSE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_BTN_SELECT_SAFE);

    DoMethod(g_app.btn_migrate, MUIM_Notify, MUIA_Pressed, FALSE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_BTN_MIGRATE);

    DoMethod(g_app.btn_rename_vol, MUIM_Notify, MUIA_Pressed, FALSE,
             (ULONG)g_app.app, 2, MUIM_Application_ReturnID, ID_BTN_RENAME_VOL);
}

int main(int argc, char **argv)
{
    Object *menustrip;
    ULONG sigs = 0;
    BOOL running = TRUE;
    LONG open_win = 0;

    (void)argc;
    (void)argv;

    MUIMasterBase = OpenLibrary((CONST_STRPTR)MUIMASTER_NAME, 11L);
    if (!MUIMasterBase) {
        Printf((CONST_STRPTR)"StartupMerge requires MUI 3.8+ (muimaster.library v11+).\n");
        return RETURN_FAIL;
    }

    AslBase = OpenLibrary((CONST_STRPTR)"asl.library", 36L);

    memset(&g_app, 0, sizeof(g_app));
    /* Check if default backup dir exists, otherwise check legacy backup dir */
    {
        char check_ss[SM_MAX_PATH];
        strncpy(g_app.backup_dir, DEFAULT_BACKUP_DIR, sizeof(g_app.backup_dir) - 1);
        if (!sm_join_path(g_app.backup_dir, "Startup-Sequence", check_ss, sizeof(check_ss)) ||
            !sm_file_exists(check_ss)) {
            char legacy_ss[SM_MAX_PATH];
            if (sm_join_path(SM_LEGACY_BACKUP_DIR, "Startup-Sequence", legacy_ss, sizeof(legacy_ss)) &&
                sm_file_exists(legacy_ss)) {
                strncpy(g_app.backup_dir, SM_LEGACY_BACKUP_DIR, sizeof(g_app.backup_dir) - 1);
            }
        }
    }
    sm_diff_init(&g_app.diff);
    init_hook(&g_diff_disp_hook, diff_display_hook);

    menustrip = build_menustrip();

    g_app.win = WindowObject,
        MUIA_Window_Title,     (ULONG)"StartupMerge 1.1 - AmigaOS Startup Migrator",
        MUIA_Window_ID,        MAKE_ID('S','M','R','G'),
        MUIA_Window_Menustrip, (ULONG)menustrip,
        MUIA_Window_Width,     MUIV_Window_Width_Visible(82),
        MUIA_Window_Height,    MUIV_Window_Height_Visible(80),
        WindowContents,        (ULONG)build_gui(),
    End;

    g_app.app = ApplicationObject,
        MUIA_Application_Title,       (ULONG)"StartupMerge",
        MUIA_Application_Version,     (ULONG)"$VER: StartupMerge 1.1 (16.12.2026)",
        MUIA_Application_Copyright,   (ULONG)"Copyright (c) 2026 Paul R. Rezendes (Acill)",
        MUIA_Application_Author,      (ULONG)"Paul R. Rezendes (Acill)",
        MUIA_Application_Description, (ULONG)"Safely migrate custom startup configurations across AmigaOS updates",
        MUIA_Application_Base,        (ULONG)"STARTUPMERGE",
        SubWindow,                    (ULONG)g_app.win,
    End;

    if (!g_app.app || !g_app.win) {
        if (g_app.app) {
            MUI_DisposeObject(g_app.app);
        }
        if (AslBase) {
            CloseLibrary(AslBase);
        }
        CloseLibrary(MUIMasterBase);
        Printf((CONST_STRPTR)"Failed to create MUI application.\n");
        return RETURN_FAIL;
    }

    setup_notifications();
    refresh_banner_from_disk();
    refresh_sys_volume_label();

    set(g_app.win, MUIA_Window_Open, TRUE);
    get(g_app.win, MUIA_Window_Open, &open_win);
    if (!open_win) {
        MUI_DisposeObject(g_app.app);
        if (AslBase) {
            CloseLibrary(AslBase);
        }
        CloseLibrary(MUIMasterBase);
        return RETURN_FAIL;
    }

    while (running) {
        ULONG id = DoMethod(g_app.app, MUIM_Application_NewInput, (ULONG)&sigs);

        switch (id) {
        case MUIV_Application_ReturnID_Quit:
            running = FALSE;
            break;

        case ID_BTN_BACKUP:
            handle_backup();
            break;

        case ID_BTN_CHOOSE_DIR:
            handle_choose_dir();
            break;

        case ID_BTN_SCAN:
            handle_scan_and_diff();
            break;

        case ID_LIST_SELECT:
            update_preview_panel();
            break;

        case ID_BTN_TOGGLE:
            handle_toggle_selected();
            break;

        case ID_BTN_SELECT_SAFE:
            handle_select_all_safe();
            break;

        case ID_BTN_MIGRATE:
            handle_migrate();
            break;

        case ID_BTN_RENAME_VOL:
            handle_rename_sys_volume();
            break;

        case ID_MENU_ABOUT:
            show_msg("About StartupMerge",
                     "StartupMerge 1.1\n"
                     "Universal AmigaOS Startup Configuration Migrator\n\n"
                     "Author: Paul R. Rezendes (Acill)\n"
                     "Copyright (c) 2026 Paul R. Rezendes (Acill)",
                     "*_OK");
            break;

        case ID_MENU_ABOUTMUI:
            DoMethod(g_app.app, MUIM_Application_AboutMUI, (ULONG)g_app.win);
            break;
        }

        if (running && sigs) {
            sigs = Wait(sigs | SIGBREAKF_CTRL_C);
            if (sigs & SIGBREAKF_CTRL_C) {
                running = FALSE;
            }
        }
    }

    set(g_app.win, MUIA_Window_Open, FALSE);
    MUI_DisposeObject(g_app.app);
    sm_diff_free(&g_app.diff);

    if (AslBase) {
        CloseLibrary(AslBase);
    }
    CloseLibrary(MUIMasterBase);

    return RETURN_OK;
}
