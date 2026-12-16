# StartupMerge

An MUI utility for AmigaOS (3.1+) that safely merges custom entries in `S:Startup-Sequence`, `S:User-Startup`, and other `S:` scripts across AmigaOS updates (such as 3.2.x → 3.3, or point updates like 3.3.1).

> **⚠️ Important:** Modifying boot scripts and relabeling system drives can be dangerous if interrupted or misconfigured. While this application has been tested to be safe on both real Amiga hardware and in emulation, the safest path is to always make a full backup of your system partition before running any OS updates. Use at your own risk; the author is not responsible for any data loss or unbootable systems.

## Features
* **Step 1 (Backup):** Saves your current `S:` scripts to `SYS:S_Backup` and records your original system volume name automatically.
* **Step 2 (Scan & Diff):** Compares your previous `S:` scripts against the newly installed OS scripts, dynamically normalizing references to your old volume name (e.g. `OS3.2:` → `SYS:`) before diffing.
* **Step 3 (Merge):** Migrates your custom assignments, paths, and startup commands into the updated OS scripts while preserving new OS boot steps.
* **Step 4 (Rename to Workbench):** Safely relabels `SYS:` to `Workbench` and injects an early-boot compatibility assign (`Assign >NIL: EXISTS <OldVol>:`) before `IPrefs` runs so legacy paths in `ENVARC:Sys/*.prefs` (backdrops, fonts, sounds) and `WBStartup` tooltypes resolve without volume requesters.

## Changes in v1.1
* Added automatic detection and normalization of any previous system volume name (`<OldVol>:` → `SYS:`) prior to diffing.
* Added early-boot compatibility assign injection in `S:Startup-Sequence` (immediately after `SetPatch`, before `IPrefs`) and `S:User-Startup`.
* Generalized backup directory to `SYS:S_Backup` (with automatic fallback to `SYS:S_323_Backup`) and updated UI wording for future OS updates.
