# Zi-Snap

> A lightweight, responsive cross-platform **screenshot & clipboard productivity tool** — combining precision screen capture, rich annotation, pinned overlays, scrolling capture, OCR / translation, screen recording, and quick clipboard history in one native app.

[简体中文](README.md) · [Build & Packaging](docs/BUILDING.md) · [Architecture & Capability Map](docs/CAPABILITY_MAP.md)

---

## Why Screenshot + Clipboard Together?

Capturing a region, extracting text, pinning a reference image, and pasting recently copied text, images, or files back into your active window are all parts of the same everyday workflow.

Built with Qt 6 and native platform APIs (AppKit / ScreenCaptureKit / Vision on macOS; Win32 / UI Automation / WinRT on Windows), **Zi-Snap** unifies **screen capture & visual editing** with **quick clipboard history** in a single lean desktop app — no extra background daemons, no focus stealing, ready whenever you invoke it.

---

## Key Features

### 1. Screen Capture & Visual Workflow

- **Precision Capture & Flexible Modes**
  - **Region capture**: Automatic window and UI element snapping, pixel magnifier with HEX / RGB color picking, pixel-level nudging via arrow keys and scroll wheel, aspect-ratio lock, and rounded-corner / shadow preview.
  - **Direct modes**: Full-screen, focused window, repeat last selection, and silent capture, with configurable finish actions (copy image, save & copy image, or save & copy file).
- **Rich Annotations & Demo Canvas**
  - Rectangles, ellipses, multiple arrow and line styles (dimension, callout, angle, wave), pens (regular / highlighter / soft), step counters (digits / letters / emoji), tiled watermark, shape connectors, laser pointer, dedicated eraser, and in-place switchable mosaic / Gaussian blur.
  - Re-edit existing annotations, multi-select and group/ungroup, move/rotate as a group, and undo/redo. Includes a **Demo Canvas** (whiteboard or transparent overlay).
- **Pinned Screenshots & Image Workspace**
  - **Pinned overlays**: Float captures above other windows with scroll-to-zoom / crop / opacity, thumbnail mode, focus mode, in-place annotation editing, and in-place OCR.
  - **Collage & Document Merge**: Freeform / grid photo collage with annotations, plus drag-to-reorder image merging to **PDF / PPTX**.
- **Scrolling Capture & Screen Recording**
  - **Scrolling capture**: Auto and manual scrolling stitch with live preview, undo last segment, and post-capture annotation.
  - **Screen recording**: MP4 (up to 60 FPS, system audio, and microphone on macOS 15+) and GIF on macOS; AVI and GIF on Windows. Supports live recording annotations and mouse click-through.
- **OCR, Translation & QR Detection (Online + Offline)**
  - **OCR**: Automatically dispatches native OS OCR (macOS Vision / Windows OCR), on-demand offline **PP-OCRv6** (Tiny ~7 MB / Standard ~31 MB), or Tesseract — with in-place cross-paragraph selection, editable reflow, original-image comparison, and word-lookup dictionary.
  - **Screenshot & Quick Translation**: Zero-config web translation (Google with MyMemory fallback), on-demand **Firefox Bergamot offline translation** (8 language packs, works offline), plus LibreTranslate and OpenAI-compatible endpoints (API keys stored in OS credential storage).
  - **QR Code Detection**: Silent multi-QR detection inside the selection with safe URL validation.

### 2. Quick Clipboard & Unified History

- **Non-Intrusive Quick Clipboard Panel**
  - Summon a compact history popup via global shortcut with instant search, number-key quick select, favorites, pin-open mode, and hover previews (text, images, color swatches, links, and file details).
  - On macOS, hosted in a native non-activating auxiliary panel so opening and dismissing never steals focus from your active app.
- **Seamless Auto-Paste & Handoff**
  - Selecting an entry restores focus to your previous window and dispatches paste automatically. Supports optional "move pasted to top", custom popup placement (cursor / screen center / last position), preview line count, and transparency.
  - Send any clipboard text straight to **Quick Translate** or any image straight to the **Image Editor**.
- **Privacy-Aware & Bounded Storage**
  - Records text, images, and files with per-type toggles and instant pause. Respects password-manager concealed clipboard markers and enforces `0700` / `0600` file permissions on Unix.
  - Defaults to 100 entries and a 256 MiB disk budget (both configurable), evicting non-favorited entries first and offering bulk cleanup of unused items.
- **Unified History Center**
  - Browse **Screenshots / Clipboard / Recordings** in one place with combined keyword, date, tag, and favorites filtering, hover preview, directory management, and safe move-to-trash deletion.

### 3. Customization & Diagnostics

- **Settings Center**: Light / Dark / System theme, WYSIWYG drag-and-drop customization for all four toolbars (Screenshot, Recording, Demo, Pin), customizable global and overlay shortcuts, and initial tool defaults.
- **Diagnostics**: Built-in rolling logs with automatic credential redaction, plus one-click local data directory access and diagnostics report export on the About page.

---

## Default Shortcuts

| Action | macOS | Windows |
| --- | --- | --- |
| Region Capture | `Control + Option + A` | `Ctrl + 1` |
| Quick Clipboard | `Control + Option + V` | `Ctrl + Alt + V` |
| Screenshot OCR | `W` | `W` |
| Manual QR Scan | `Q` | `Q` |
| Magnifier Color Format | `Tab` | `Tab` |
| Collapse / Expand Toolbar | `F1` | `F1` |

> Global hotkeys for full-screen capture, focused window, repeat capture, scrolling capture, screen recording, demo canvas, and quick translate can all be configured under **Settings → Global Hotkeys**.

---

## Requirements & Building

- **macOS**: Apple silicon Mac running macOS 14 or later (microphone capture requires macOS 15+; Screen Recording and Accessibility permissions are needed for capture and auto-paste).
- **Windows**: Windows 10 / 11 x64.

See [docs/BUILDING.md](docs/BUILDING.md) for build, test, and packaging instructions, and [docs/CAPABILITY_MAP.md](docs/CAPABILITY_MAP.md) for architecture boundaries.

---

## Attribution & License

Zi-Snap builds on open-source code and design assets from [SnowAir](https://github.com/CM-idea/SnowAir) and is licensed under the **Apache License 2.0**. See [LICENSE](LICENSE) and [NOTICE](NOTICE) for full license terms and third-party attributions.
