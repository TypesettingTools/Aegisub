# Subbl: requirements specification (draft 1, 2 December 2026)

Concept based on the Aegisub subtitle editor. Items marked *(verify)* are assumptions that still need a test or a code check.

## 1. Purpose and scope

A cross-platform editor for typesetting and translating comics, manga and webtoons. It keeps Aegisub's workflow and its ASS, libass and Lua automation compatibility, and replaces the video and audio parts with an image-based screen. Pages play the role that video frames have in Aegisub.

Platforms: Windows, macOS, Linux. Android is out of scope.

## 2. Technology decisions

| Area | Decision |
|---|---|
| UI toolkit | Qt 6 (C++), not wxWidgets |
| Text renderer | libass |
| Scripting | Aegisub-compatible Lua automation (LuaJIT with 5.2 compatibility, *verify*) |
| Core code | Reuse Aegisub's non-GUI libraries; extract the ASS model and automation host from GUI code (*verify* in code review) |
| PDF | Qt PDF (built on PDFium) |
| Other images | Toolkit decoders or small libraries (PNG, JPEG, WebP; CBZ as ZIP of images) |
| FFmpeg / ffms2 | Not used; may return later as an optional plugin |
| Audio, FFTW | Removed |
| Spell checking | Hunspell dictionaries kept |

Licence: check LICENCE and each source file before copying code; check Qt PDF and PDFium terms for the planned distribution.

## 3. Architecture

1. Core library (no GUI): project model, ASS script, page and strip layout, time slots, libass wrapper, text measurement, Lua automation host, spell checking, TXT export.
2. Qt application: menus, toolbars, Pages panel, screen, seek bar, grid, edit box, visual tools, dialogs, preferences.
3. Compatibility tests: real ASS files and Lua scripts that must give the same results as in Aegisub.

## 4. Project file

- One ZIP-based container with a custom extension.
- `script.ass`: canonical subtitle data as normal ASS text; the source of truth.
- `project.json`: page order, per-page size, strip layout, hidden time slots, chapter markers, editor state (zoom, selection, number-box toggle, linked-move setting).
- Page images, embedded or linked (user choice), plus cached thumbnails.
- Comic-specific data stays out of the ASS body, except bubble serial numbers, stored in the Effect field.
- Export as .ass gives a clean file any ASS tool can read. Importing an .ass creates a project; pages can be attached afterwards.
- The `YCbCr Matrix` header line and all unknown ASS header/section data are preserved unchanged.

## 5. Pages, images and strips

- **Per-page resolution:** each page stores its real pixel size and is rendered at that size; layout resolution (`LayoutResX/Y`) is set to match when rendering (*verify* in libass tests). Scripts still see one script resolution.
- If all pages share a width, a shared `PlayResX` with per-page height is preferred. If widths differ, warn that position-based scripts may be inaccurate on some pages.
- **Hidden time slots:** page N covers a fixed slot (for example N to N+1 s); all lines on a page share it. Keeps the file valid ASS and scripts working. Times are never shown in the UI.
- **Webtoon and long strips (method A with C):** a strip is stitched into one tall page; the screen scrolls continuously over stacked pages and strips with no gaps; the seek slider maps to scroll position with markers at page, strip or chapter boundaries; selecting a grid line scrolls to its position.
- Inputs: PNG, JPEG, WebP, folders, CBZ, PDF (Qt PDF).

## 6. Main window

Layout: Pages panel on the left (full height, thumbnails, scrollbar); menu bar (File, Edit, Subtitle, Screen, Automation, View, Help); toolbar (same background as menu bar); vertical visual tools bar left of the screen; screen with libass text over the current page or strip; seek bar under the screen (draggable slider with page markers, position as a share of total pages, 100% = last page); edit box; subtitle grid at the bottom.

Removed: audio waveform panel, horizontal zoom, vertical zoom, audio volume, play / play current line / stop buttons, current time and frame display, the box with time relative to the subtitle start and end.

### Toolbar (in order)

New subtitles, Open a subtitles file, Save the current subtitles, Zoom image in, Zoom image out, Open the styles manager, Open script properties info, Open fonts collector, Open automation manager, Open styling assistant, Open translation assistant, Open spell checker, Configure Aegisub, Cycle through tag hiding modes.

### Menus

File, Edit, Subtitle, View, Automation and Help keep all functions that do not need audio, video, time or frames. The Timing and Audio menus are removed. Karaoke functions are removed.

File menu: New Subtitles (Ctrl-N), Open Subtitles... (Ctrl-O), Open Subtitles with Charset..., Open Autosaved Subtitles..., Save Subtitles (Ctrl-S), Save Subtitles as... (Ctrl-Shift-S), Export Subtitles..., Recent, Properties..., Attachments..., Fonts Collector..., New Window, Exit (Ctrl-Q). Open Subtitles from Video is removed. Export Subtitles... opens the Export dialog (section 12), which also offers TXT as an output format. The toolbar and the screen controls have no export button.

Screen menu (was Video): Open Image(s), Close Image(s), Recent; Detach Screen; Set Zoom; Reset Screen Pan. Removed: Use Dummy Video, Show Video Details, all timecode entries, keyframes section, Override AR, Show Overscan Mask, Jump to entries.

Screen context menu (right-click): Add bubble (shape submenu), Add text for bubble; Save PNG snapshot, Copy image to Clipboard; the same two "(no subtitles)" and "(only subtitles)"; Reset Screen Pan. "Copy coordinates to Clipboard" is removed.

### Edit box

All functions kept except the time and frame radio buttons and the longest-line character count. Enter commits and moves to the next line. Auto-commit is on by default. Shift+Enter inserts `\N`, Ctrl+Enter inserts `\n`. Double-click selects the whole text. Ctrl+Z / Ctrl+Y undo and redo.

### Subtitle grid

- Columns: #, Style, Text, plus optional columns that do not need time. Start, End and CPS removed.
- All functions kept except those needing audio, video, time or frames.
- Selecting a line scrolls the screen to its page; Enter moves the selection to the next line.
- A warning mark shows on lines with problems (section 11).
- Right-click menu: Insert (before), Insert (after), Duplicate Lines, Swap Lines, Join (concatenate), Cut Lines, Copy Lines, Paste Lines, Paste Lines Over..., Delete Lines, plus the Subbl additions. Comment Lines, Set style, Set actor are not included.
- Paste Lines Over... has checkboxes: Comment, Layer, Style, Actor, Margin Left, Margin Right, Margin Vertical, Effect, Text.

## 7. Visual typesetting tools

Kept, with Aegisub's shortcuts: Standard mode; Position (A); Drag subtitles (S); Rotate Z (D); Rotate X/Y (F); Perspective quad (G) with second quad, lock switching, 3D grid, `\org` mode; Scale X/Y (H); Clip rectangle (J); Clip vector (K) with control-point editing, line/bezier append, convert, insert/remove point, freehand and smoothed freehand.

In Standard mode double-click adds bubbles; setting a position by double-click stays in the Position tool. The drag tool moves a bubble together with its text when linked move is on.

## 8. Layers

ASS layers are kept: higher layers draw on top. Bubbles start on layer 0, their text lines on layer 1. The layer field accepts negative values.

## 9. Bubble system

- **Add bubble:** double-click on empty space in Standard mode, tool button with shape picker, or right-click menu. Shapes are predefined ASS drawings (rectangle, rounded rectangle, oval, speech bubble with tail, thought bubble, shout burst, caption box).
- A bubble is a normal line: layer 0, `\p1`, `\an7`, `\pos` at top-left, white fill, black outline. Resize with the Scale tool (`\fscx`, `\fscy`).
- **Serial number:** one sequence across the whole project, in the Effect field: `bubble N` for the shape, `text N` for its text line. Karaoke templates are not supported with this prefix.
- **Add text for bubble:** double-click a bubble or right-click menu. Adds a layer 1 line with `\an5`, centred, same number. If the bubble already has one, that line is selected.
- **Number boxes:** small black box with the number above the bubble's top-left corner. Editor overlay only, never in snapshots, copies or exports. A toggle shows or hides all. Constant on-screen size at any zoom.
- **No margins:** line breaks are controlled by `\N`; `\pos` overrides margins.
- **Linked move (setting):** moving a bubble moves its text by the same offset.
- **Renumber:** command and button; renumbers bubbles and their text lines together. Numbers never change automatically; deleting leaves gaps.
- **Wrapping:** new projects use `WrapStyle: 0`. Lines may carry `\q`, which fit respects.

## 10. Fit text to bubble

- Two buttons: selected text line, and whole project (one undo step each).
- Changes the font size and inserts `\N` only where a line is too wide. User-typed breaks are kept.
- Text without spaces (Japanese, Chinese) wraps between characters using ICU line-break rules.
- Each shape stores an inscribed rectangle as the usable text area.
- A minimum font size applies; if text cannot fit, the line is left unchanged and warned.
- Measurement follows inline tags: `\fn`, `\fs`, `\fscx`, `\fscy`, `\fsp`, `\b`, `\i`, `\r`, `\bord`, `\xbord`, `\ybord` and style defaults. Several `\fs` values in a line are scaled by the same ratio.
- Drawings in text lines are measured by true bounding box (including bezier extents) using `\p` scale, `\fscx`, `\fscy`, `\pbo`; a drawing is an unbreakable item.
- When fitting shrinks a line, drawings are scaled by the same ratio via `\fscx`/`\fscy`: existing values are multiplied, equal pairs rewritten in place, tags stay in the drawing's own block.
- A first version could be an automation macro to test measurement (*verify* that a text measuring function exists in the Lua API).

## 11. Warnings

No timecodes exist, so animated tags have no meaning.

- **Animated tags:** `\fad`, `\fade`, `\move`, `\t` (including on clips and rotations); karaoke tags `\k \K \kf \ko \kt` are listed too.
- **Save warning:** on save, export and after fitting, a dialog lists every affected line by grid line number, with page and tags found, and a Go to line action. Buttons: Save anyway, Cancel, Remove these tags. No "don't show again".
- **Remove these tags** (one undo step): `\move` becomes `\pos` at the start point; `\fad`, `\fade` and whole `\t(...)` blocks removed; karaoke tags removed.
- **Grid warning mark:** one symbol per line, tooltip lists reasons: animated or karaoke tags, failed fit, bubble without text line, text line without bubble, duplicate serial number.
- libass shows animated tags as one frozen state; known limit of the page-slot design.

## 12. Export and TXT

- File > Export Subtitles... opens the Export dialog as in Aegisub: Filters list with checkboxes (Move Up, Move Down, Select All, Select None), description box, Text encoding dropdown. Kept filters: Clean Tags ("Clean subtitle lines by re-arranging ASS tags and override blocks within the lines") and Fix Styles ("Fixes styles by replacing any style that isn't available on file with Default."). Removed: Karaoke template, Transform Framerate. No TXT filter; TXT is an output format (below).
- **Decision:** Export as TXT is a `SubtitleFormat` (`.txt`), not a filter. In Aegisub, filters only transform the ASS file and the output format is chosen by file extension through `SubtitleFormat`, so a TXT writer fits there. The Export dialog offers it as a format option (for example an Output format dropdown with ASS and TXT); when TXT is chosen, the filters that only make sense for ASS output (Clean Tags, Fix Styles) are skipped and the Text encoding dropdown still applies.
- TXT content: only text lines (layer 1 with a serial number), ordered by serial number, one empty line between them; plain subtitle lines not exported.
- Override tags removed; `\N` and `\n` become a space, so one bubble's text is one line; commented lines skipped.
- Encoding: all Aegisub encodings plus an extra entry, Unicode (UTF-8 with BOM), the default. The choice is saved in settings and applies to ASS and TXT output. Line-ending choice is a possible addition.
- Purpose: raw text in order for use in a standard image editor.

## 13. Preferences

All Aegisub preferences kept except audio-related ones.

Screen page (was Video): Show pages in slider (was Show keyframes in slider); Only show visual tools when mouse is over screen; Scrolling / Ctrl+Scrolling / Shift+Scrolling on the screen (resize box, reversed, zoom, reversed, pan, X/Y swapped, nothing); Default Zoom; Screenshot save path; Layout Resolution and YCbCr Matrix (kept).

Removed: Seek video to line start on selection change, Automatically open audio when opening video, Fast jump step in frames, the Script Resolution section.

Advanced: Video entry renamed Text Rendering; Subtitles provider renamed Text provider (read-only if libass is the only one); Video provider and FFmpegSource entries removed.

## 14. Compatibility requirements

- ASS files written by the app open in Aegisub and other ASS tools; bubbles and text are ordinary lines.
- libass is the only renderer.
- Aegisub Lua scripts and macros run unchanged where they do not depend on time or video.
- Unknown header sections and extradata are preserved.

## 15. Risks and items to verify

1. Refactoring needed to separate the ASS model and automation host from wxWidgets (see aegisub-review.md).
2. libass handling of `\an7` drawings not starting at the origin, outline thickness under scaling, `LayoutRes` use.
3. Wrapping width of positioned `\an5` lines under `WrapStyle: 0`.
4. Performance and memory of very tall strips with blur and clip.
5. Scripts that read or write times on a page-slot timeline.
6. Scripts that assume a single `PlayRes` when pages differ.
7. Whether target users' scripts use the Effect field.
8. Licences of reused code, Qt PDF and added libraries.

## 16. Phases

1. Spikes: tall strip rendering speed; image sequence with different page sizes; four or five well-known Lua scripts against a page-slot script; `\an7`/`\an5` behaviour; headless core extraction.
2. Core without UI: project file, ASS round trip, page layout, TXT export.
3. Minimal Qt shell: pages panel, screen with libass overlay, grid, edit box.
4. Bubbles and fit text: shapes, numbering, number boxes, fit, warnings.
5. Visual tools: section 7.
6. Remaining features: automation manager, styles manager, fonts collector, assistants, spell checker, preferences, packaging, tests on three systems.
