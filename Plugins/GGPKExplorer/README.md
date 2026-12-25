# GGPKExplorer — POE2Fixer Plugin

A browser for Path of Exile 2's game content (`Content.ggpk` and the bundle index) inside
POEFixer: a searchable file tree with viewers for the game's formats, extraction and
export.

## What It Does

- **File tree** of the game content with a navigation bar, quick jump, bookmarks and
  keyboard shortcuts.
- **Search** by file name, by file content and inside DAT tables.
- **Viewers**:
  - DAT tables (with a schema), with a cell editor and import/export;
  - images (DDS and others), text, hex;
  - PSG passive skill graphs and the skill tree;
  - 3D models (.sm, .smd, .ast skeletons, and the model an .ao names) with their textures and
    animation playback; materials (MAT tables), terrain;
  - audio.
- **Extract** files or folders and **Save As** into other formats.

Browsing, searching and extracting never change the game files. Saving in the DAT editor,
importing, **Replace File**, **Replace in Files** and saving in the Text tab (an .ao
included) DO write into the game content,
and those writes are flushed to disk automatically: back up your game folder before you
save an edit, and expect the game's own file check to restore modified files.

## Disclaimer

Community third-party plugin for POE2Fixer. Use at your own risk. Not affiliated with
Grinding Gear Games.
