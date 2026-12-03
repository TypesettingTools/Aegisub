# Aegisub code review for Subbl

Static reading of this repository (base commit 53c4dc9). Nothing was compiled: the review environment had no Boost, ICU, libass, LuaJIT or meson and package installs were disabled. Everything below is from reading code and from the include-closure script, not from a build or a test run.

## Summary

The plan looks feasible. The ASS model, the format readers/writers and the libass wrapper are close to separable. The main risk is the Lua automation host, which is wired to `agi::Context` and through it to the video and audio controllers.

## Findings

### libass provider
- `src/include/aegisub/subtitles_provider.h`: `LoadSubtitles(AssFile*, int time = -1)` and `DrawSubtitles(VideoFrame&, double time)`. A page can be rendered as a "frame" at its own size.
- `src/subtitles_provider.cpp` filters lines with `!(line.Start > time || line.End <= time)`. This is why the hidden page time slot works: a page renders the lines in its slot.
- `src/subtitles_provider_libass.cpp` sets `ass_set_frame_size` and `ass_set_storage_size` from the frame dimensions, so per-page size is natural. wx use is small (`wx/intl.h`, `wxThread::IsMain`).
- `src/video_frame.h` is a plain BGRA buffer.

### ASS model and formats
- `ass_dialogue`, `ass_parser`, `ass_override`: about 12 to 19 headers each, 0 to 2 wx headers. Good extraction candidates.
- Subtitle formats: 23 to 28 headers each in the closure.
- `ass_file.cpp` closure is 24 files but reaches `Context` and `Project`: `GetEffectiveLayoutResolution(agi::Context*, ...)` uses `c->project->VideoProvider()`. Needs a small interface or a plain size parameter.

### Lua automation (main risk)
- `auto4_lua.cpp` closure is 48 files with 14 wx headers and reaches the context, project, video and audio controllers.
- Lua API functions touching video or time: `frame_from_ms`, `ms_from_frame`, `video_size`, `keyframes`, `project_properties`, `get_audio_selection`. Without video the video functions already return nil, which is the behaviour Subbl wants for time-based calls.
- `auto4_lua_assfile.cpp`: 23 files, 3 wx. `auto4_base.cpp`: 30 files, 10 wx.
- Plan: replace `agi::Context` in the host with a narrow interface and stub the video/audio/keyframe members. The spike should list exactly which Context members are used.

### Export
- `subtitle_format_txt.cpp` and `dialog_export.cpp`: formats are chosen by file extension through `SubtitleFormat`; export filters only transform the ASS file. "Export as TXT as a filter" does not fit this. Preferred: a TXT `SubtitleFormat` selectable in the Export dialog. Needs a design decision.

### GUI
- `visual_tool` closure is 36 files with 8 wx. The visual tools will be rewritten in Qt; the math can be reused.

## Closure measurements

Produced with `tools/closure.py` (include-closure counts per entry file, wx headers counted separately). Counts are of headers reachable from each `.cpp`.

| Entry | Files | wx headers | Notes |
|---|---|---|---|
| ass_dialogue / ass_parser / ass_override | 12-19 | 0-2 | clean |
| subtitle formats | 23-28 | n/a | clean |
| subtitles_provider_libass | 12 | 5 | small |
| auto4_lua_assfile | 23 | 3 | ok |
| ass_file | 24 | n/a | reaches Context, Project |
| auto4_base | 30 | 10 | |
| auto4_lua | 48 | 14 | reaches video/audio controllers |
| visual_tool | 36 | 8 | GUI |

## Not verified
- That the extracted core builds, and that Aegisub's own Lua tests (`automation/tests`) pass against it.
- LuaJIT 5.2-compat behaviour.
- Everything about libass behaviour with large pages, `\an7` drawings and `LayoutRes`.
