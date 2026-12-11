# Changelog

## 0.40.0 - 2026-12-11

- Golden dump no longer prints the image payload hash: identical bytes
  produced build-dependent hashes between the package build and the
  full workspace build. Size, dimensions, decode and flip stay pinned.
  Adds the image-lab golden (41 render fixtures).


## 0.39.0 - 2026-12-11

- Skip hidden XObjects and annotations.

- Form, image and annotation emission honours the view maxima visibility flag.

## 0.38.0 - 2026-12-11

- Optional content suppression.

- BDC/EMC around /OC marked content skips op emission for groups that are
  OFF by default, including nested marked content.

## 0.37.0 - 2026-12-11

- Image decode and flip flags (ABI 22 / list 20).

- Display-list image entries carry the /Decode mapping and flip_x/flip_y
  derived from the placement CTM, so raster can apply both.

## 0.35.0 - 2026-12-10

- Page /Rotate 90/180/270 is baked into the initial display-list CTM, so
  content, annotations and their /Matrix are presented in the rotated
  orientation. Adds rotate-content and annotated-rotate goldens
  (33 render fixtures).


## 0.34.0 - 2026-12-10

- Form XObjects and annotation appearances now emit SAVE/RESTORE around
  their content, so clips, alpha and blend modes no longer leak into the
  caller. This fixes later annotations being clipped by earlier ones.
  All form/annotation goldens include the new pairs.


## 0.33.0 - 2026-12-10

- Type3 text honours the invisible text rendering mode (Tr 3): the
  CharProc is skipped while the advance still applies. Adds an invisible
  Type3 fixture/golden (28 render fixtures).


## 0.32.0 - 2026-12-10

- Transparency groups: forms with /Group /S /Transparency emit
  GROUP_BEGIN (isolated/knockout flags) and GROUP_END around their
  content. ABI 21, display-list format 19; goldens cover isolated and
  plain groups (26 render fixtures).


## 0.31.0 - 2026-12-10

- ExtGState soft masks are resolved in the scope that applies the
  graphics state, so form/annotation appearances apply their own /SMask
  groups. Adds a form-softmask golden (23 render fixtures).


## 0.30.0 - 2026-12-10

- Text rendering modes (Tr): text entries carry the mode plus the stroke
  colour and line width captured at show time. ABI 20, display-list
  format 18; goldens include the new fields.


## 0.29.0 - 2026-12-10

- Form XObjects and annotation appearances are clipped to their /BBox: a
  RECT + CLIP pair is emitted before the stream is interpreted, so
  appearance artwork can no longer paint outside its box. Existing
  goldens for form fixtures now include the clip pair.


## 0.28.0 - 2026-12-10

- Display lists now carry the resolved font programs (fonts table) and
  per-glyph gids/advances (glyphs table) for every TEXT entry, resolved
  with the scope active at interpretation time. This makes text inside
  form/annotation resources self-contained. ABI 19, display-list format
  17; goldens regenerated.


## 0.27.0 - 2026-12-10

- Type3 text: text showing on a Type3 font interprets each CharProc
  inline with FontMatrix x size x text matrix x CTM, so glyph artwork is
  baked into the display list (no new ops; ABI unchanged).


## 0.26.0 - 2026-12-10

- Image entries carry the image /SMask (mask buffer and dimensions), so
  rasterisers can composite it. ABI 18, display-list format 16; goldens
  regenerated.


## 0.25.0 - 2026-12-10

- Soft masks: `gs` with /SMask emits SOFT_MASK_BEGIN (kind 60), the mask
  form content, and SOFT_MASK_END (kind 61). ABI 17, display-list format
  15; goldens regenerated.


## 0.24.0 - 2026-12-10

- Text entries keep the original shown bytes (raw_offset/raw_length) so
  consumers can decode Type0 two-byte codes. ABI 16, display-list format
  14; goldens regenerated.


## 0.23.0 - 2026-12-09

- Transparency state: `gs` emits SET_FILL_ALPHA, SET_STROKE_ALPHA and
  SET_BLEND_MODE (kind 50-52) from the ExtGState; blend names map to
  QwPdfBlendMode. ABI 15, display-list format 13 (goldens regenerated).


## 0.22.0 - 2026-12-09

- Fix: colour operators were case-inverted (lowercase rg/g/k emitted stroke
  colours, uppercase emitted fill). Lowercase now sets the fill colour and
  uppercase the stroke colour, as the spec requires. Goldens regenerated.
  ABI and display-list format are unchanged.


## 0.21.0 - 2026-12-09

- Image table entries now carry bits_per_component and color_components, so
  consumers can interpret raw sample payloads without extra lookups. ABI 14,
  display-list format 12 (goldens regenerated).


## 0.20.0 - 2026-12-09

- MESH_GOURAUD also covers tensor-product patches (type 7). Adds a fixture
  and golden; ABI and display-list format unchanged. Mesh shading now covers
  types 4, 5, 6 and 7.


## 0.19.0 - 2026-12-09

- MESH_GOURAUD also covers Coons patch meshes (type 6), which arrive as a
  tessellated grid. Adds a fixture and golden; ABI/format unchanged.


## 0.18.0 - 2026-12-09

- MESH_GOURAUD also covers lattice shadings (type 5), sharing the vertex and
  triangle tables. Adds a lattice fixture and golden; ABI and format stay at
  13/11.


## 0.17.0 - 2026-12-09

- New append-only op MESH_GOURAUD (kind 40) with vertex/triangle tables in
  the display list: `sh` on a type 4 stream emits the mesh with the CTM.
  Adds a mesh fixture and golden; ABI 13, display-list format 11 (16 fixtures
  regenerated).


## 0.16.0 - 2026-12-09

- Inline images: on BI the interpreter takes the next scanned inline image
  from the view snapshot, emits an IMAGE op with the unit square and the
  current CTM, then resumes lexing at the recorded EI offset. ABI 12.


## 0.15.0 - 2026-12-09

- Uncoloured tiling patterns (PaintType 2) are accepted: the colour operands
  of `scn` are converted to RGB, baked as the first op of the tile range
  (SET_FILL_COLOR) and installed in the tile's graphics state, so repeated
  tiles paint with the colour selected at use time. ABI and format unchanged.


## 0.14.0 - 2026-12-09

- Multi-stop shading ramps: display lists gain stops/ramps tables and shading
  ops carry ramp_index. Stitched (type 3) functions therefore render as
  piecewise gradients; a 2-stop ramp still uses the op's exponent. ABI 11,
  display-list format 10 (goldens regenerated, 12 fixtures).


## 0.13.0 - 2026-12-09

- Tiling patterns: `/P scn` records a QwPdfRenderPattern (bbox, steps,
  matrix, paint type) with the tile content interpreted once in pattern
  space into an op range, and fill/stroke ops carry pattern_index (-1 for
  solid). Consumers repeat the range per tile, clipped to the path. Adds a
  pattern fixture and golden; ABI 10, display-list format 9.


## 0.12.0 - 2026-12-09

- New append-only op SHADING_RADIAL (kind 31): `sh` records the two circles
(x0 y0 r0 x1 y1 r1), RGB endpoints, exponent, extend flags and CTM.
  ABI 9; display-list format 8 (goldens regenerated, 10 fixtures).


## 0.11.0 - 2026-12-09

- New append-only op SHADING_AXIAL (kind 30): `sh` resolves the shading in
  the current scope and records the axial coordinates, the two RGB endpoint
  colours, the function exponent, the extend flags and the CTM. ABI 8;
  display-list format 7 (goldens regenerated).


## 0.10.0 - 2026-12-09

- The interpreter now carries a chain of view resource scopes: forms create
  a child scope (so nested forms resolve against their parent), annotation
  appearances get their own scope, and text widths/images resolve through
  the active scope. Behaviour on existing fixtures is unchanged; goldens
  guard it. ABI stays 7.


## 0.9.0 - 2026-12-09

- Annotation normal appearances (/AP /N) are painted on top of the page:
  the appearance /BBox is mapped onto the annotation /Rect, the form /Matrix
  is applied and the stream is interpreted with the regular pipeline.
  State dictionaries pick /AS (or the first entry). Appearance-local
  /Resources are not scoped yet. ABI 7; the display-list format stays 6.


## 0.8.0 - 2026-12-09

- Golden regression for display lists: `pdfrenderdump` prints a canonical
  digest (kind, CTM, geometry, text/font, image media + FNV-1a payload hash)
  and `tests/pdf_render_golden.py` compares it with checked-in files for
  every fixture (encrypted fixtures stay in the unit test). Set
  QW_UPDATE_GOLDEN=1 to regenerate after an intentional format change.


## 0.7.0 - 2026-12-09

- Form-local resources are used: text width resolves the font against the
  current form's /Resources and images inside a form are fetched from that
  scope. The form name is tracked as a scope stack (depth 16). ABI/list stay
  at 6; this is a behaviour fix.


## 0.6.0 - 2026-12-09

- Form XObjects are expanded recursively: their filters-decoded content is
  interpreted with /Matrix concatenated into the CTM, the graphics state is
  saved/restored around the form and recursion is capped at 16. Form-local
  resources are not consulted yet (fonts fall back to half an em when the
  name does not resolve against the page). ABI/list version 6.


## 0.5.0 - 2026-12-09

- Text advances are measured: the interpreter calls the view package's font
  width lookup (simple /Widths/MissingWidth, Type0 /W/DW) and falls back to
  half an em when a font resource cannot be resolved. TJ array numbers shift
  the text matrix directly. ABI/list version 5.


## 0.4.0 - 2026-12-09

- IMAGE ops are emitted where Do appears, in content order, with the unit
  square placement and the CTM in effect. The payload comes from the page
  image table, so codec streams keep their original media type (jpeg, jp2,
  ccitt, jbig2) instead of the re-encoded PNG.
- Form XObjects are still not traversed: their Do is ignored. ABI/list
  version 4.


## 0.3.0 - 2026-12-09

- BT/ET interpreter: Tf/Td/TD/Tm/T*/TL/Tj/TJ/'/" now emit TEXT ops in
  content order with the text matrix (Tm) recorded per run, literal/hex
  string escape decoding (Latin-1 to UTF-8) and an approximate half-em
  advance. ABI/list version 3.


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
