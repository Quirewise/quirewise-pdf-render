# Changelog

## 0.2.0 - 2026-12-09

- Display list v2: QW_PDF_RENDER_OP_TEXT and QW_PDF_RENDER_OP_IMAGE with a
  string blob and text/image tables. Text/image ops come from the view
  package's positioned-run snapshot (v1 does not interpret BT/ET yet) and are
  appended after the path ops in run order. ABI and list version bumped to 2.

## 0.1.0 - 2026-12-09

- New package: content stream to versioned display list (v1).
- Ops: paths (move/line/curve/rect/close), paint (fill/stroke/fill-stroke),
  clip, end-path, save/restore, set-transform, fill/stroke colour, line width.
- `quirewise-pdf-view` gained a borrowed page-content accessor for this package.
