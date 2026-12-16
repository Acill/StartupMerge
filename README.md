# StartupMerge v1.1

A native AmigaOS (m68k) MUI-based guided utility designed to safely preserve custom and BestClassicWB startup configurations across operating system upgrades (e.g. 3.1.4 &rarr; 3.2, 3.2.x &rarr; 3.3, 3.3 &rarr; 3.3.1).

**Author:** Paul R. Rezendes (Acill)  
**Email:** info@acill.com  
**Website:** [https://acill.com](https://acill.com)  

---

> [!IMPORTANT]
> **BACKUP & DATA-LOSS DISCLAIMER**  
> **Always back up your entire system disk / partition (or create a full clone/image of your CF card or drive) BEFORE installing any OS updates or running system merge utilities.**  
> While StartupMerge automatically creates safety copies of original files (`S:Startup-Sequence.33orig`, `S:User-Startup.33orig`) and pre-install backups in `SYS:S_Backup/`, modifying boot scripts carries inherent risk. The author assumes **NO** responsibility for data loss, unbootable drives, or software conflicts. Proceed at your own risk.

---

## Features & 4-Step Guided Workflow

1. **Step 1 &ndash; Pre-Install Backup:**
   - Creates timestamped, byte-verified backups of `S:Startup-Sequence`, `S:User-Startup`, and `S:Shell-Startup` into `SYS:S_Backup/` (or a custom drawer selected via ASL requester).
   - Automatically detects legacy `SYS:S_323_Backup/` if present.

2. **Step 2 &ndash; Smart Diff & Review:**
   - Parses startup scripts while preserving multi-line `If`/`EndIf` blocks as single atomic entries.
   - Compares your pre-update scripts against the newly installed OS scripts, ignoring whitespace and comments.
   - Multi-column MUI Listview categorizing items into `[Assign]`, `[Path]`, `[Patch/Commodity]`, `[Hardware/MMU]`, `[If/EndIf Block]`, and `[Command]`.
   - Defaults custom assigns, tools, and patches to **[Include]**, while defaulting potential core OS conflicts (`SetPatch`, `LoadModule`, `AddBuffers`, `BindDrivers`) to **[Skip]** with safety warnings.

3. **Step 3 &ndash; Safe Migration:**
   - Backs up untouched new OS files as `.33orig` before any modification.
   - Cleanly inserts selected `Startup-Sequence` entries before `LoadWB` and appends `User-Startup` entries.
   - Injects non-blocking legacy volume compatibility assigns (`Assign >NIL: EXISTS <OldVol>:`) so legacy references continue resolving without system requester popups.

4. **Step 4 &ndash; System Volume Rename:**
   - Detects the current `SYS:` volume name using `NameFromLock()`.
   - Safely relabels the boot partition to **Workbench** using `Relabel()`, checking first for any device name collisions.
   - Automatically replaces hardcoded `<OldVolumeName>:` references in `S:Startup-Sequence` and `S:User-Startup` with `SYS:`.
   - Injects legacy volume assigns near the top of `S:Startup-Sequence` (immediately after `SetPatch`) and in `S:User-Startup`.

---

## Changes in v1.1

- **Boot Volume Requester Fix:**
  - Removed `If NOT Exists <old_vol>:` which triggered AmigaDOS system requesters (*"Please insert volume..."*) when volumes were unmounted or renamed.
  - Replaced with clean non-blocking `Assign >NIL: EXISTS <old_vol>:` / `If WARN` / `Assign <old_vol>: SYS:` / `EndIf` blocks.
  - Automatically scans for and purges obsolete `If NOT Exists` blocks from previous runs.
- **Early Boot Compatibility Assign:**
  - Injected compatibility assign near the top of `S:Startup-Sequence` (immediately after `SetPatch`), ensuring legacy assigns exist before early boot tools, `IPrefs`, and `ENVARC:Sys/*.prefs` load.
- **On-Disk Script Volume Normalization:**
  - Scans `S:Startup-Sequence` and `S:User-Startup` during volume rename and replaces remaining case-insensitive references to the old volume with `SYS:`, keeping the fallback compatibility assign block intact.
- **Universal OS Update Support:**
  - Generalized for public release across any AmigaOS upgrade (3.1.4, 3.2, 3.2.1, 3.2.2, 3.3, etc.).
  - Default backup directory updated to `SYS:S_Backup/` with transparent fallback to `SYS:S_323_Backup/`.
  - Universal version-neutral UI terminology and status messaging.

---

## Requirements & Installation

- **Architecture:** m68k-amigaos &ge; 3.1 (68020+ CPU recommended).
- **Libraries:** MUI 3.8+ (`muimaster.library`).
- **Stack:** 65536 bytes recommended.

### Installation
Copy both `StartupMerge` and `StartupMerge.info` into the same directory on your Amiga.

From Shell:
```amiga
Stack 65536
StartupMerge
```
From Workbench: Double-click the `StartupMerge` icon.

---

## License & Copyright

Copyright &copy; 2026 Paul R. Rezendes (Acill). Released as freeware on Aminet.
