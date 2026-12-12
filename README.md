> **已合并（2026-12-12）**：本仓库与另外两个 PDF 组件仓库合并为 [quirewise-pdf-sdk](https://github.com/Quirewise/quirewise-pdf-sdk)。本仓库的代码位于新仓库的 `render/` 子目录，完整历史已导入。本仓库已归档，只读。

# quirewise-pdf-render

PDF 内容流 → **版本化显示列表**（M1，v1 子集）。

v1 覆盖路径与图形状态：

- `q/Q`、`cm`、`w`、`RG/rg/G/g/K/k`；
- `m/l/c/v/y/h/re`（`v`/`y` 归一化为三次曲线）；
- `f/F/f*`、`S/s`、`B/b/B*/b*`、`W/W*`、`n`；
- 每条路径/几何 op 记录当时的 CTM；
- TEXT 由 BT/ET 解释器在内容顺序中发出（Tf/Td/TD/Tm/T*/TL/Tj/TJ/'/"），
  记录 Tm 矩阵、字号、颜色与字符串表；字宽尚未接入，advance 用半 em 近似；
- IMAGE 在 Do 出现处发出（内容顺序），放置用单位正方形 + 当时 CTM；载荷
  来自页面图像表，编解码载荷保持原始 media type；Form XObject 暂不展开。

显示列表格式是长期 ABI：op 只追加、编号不复用、每个记录带 `kind`/`size`，
未知 op 由消费者按 `size` 跳过。v1 的 `size == sizeof(QwPdfRenderOp)`。

文本、图像 XObject、shading/pattern/function、注释外观流是后续增量；它们的
op 编号保持空缺，追加时不影响已发布的编号。

## 依赖

```
quirewise-types ← quirewise-core ← quirewise-pdf ← quirewise-pdf-view ← quirewise-pdf-render
```

页面内容由 `qw_pdf_view_page_content()` 借出（已解码、已拼接），渲染包不重复
解析 PDF 对象模型。

## 构建

```cmake
add_subdirectory(quirewise-pdf-render)
target_link_libraries(app PRIVATE Quirewise::PdfRender)
```

## 状态

v1 原型：用于验证显示列表结构与内容流解释管线；R2（RGBA 输出）仍待应用层确认
归属 M0 还是 M1。

## 内联图像

`BI … ID <data> EI` 由 view 扫描并给出偏移与载荷；解释器在 `BI` 处产出
`IMAGE`（单位正方形 + 当时 CTM），然后从 `EI` 之后继续词法。目前支持
无过滤样本与 DCTDecode。

## 阴影

`sh` 在显示列表里产出 `SHADING_AXIAL`（kind 30，轴向端点）或
`SHADING_RADIAL`（kind 31，两个圆）：两个 RGB 端色、函数指数、extend 与
CTM。端色之外还有 `stops/ramps` 表：FunctionType 3（stitching）按线段给出
多段色带，FunctionType 0（采样）折线化为最多 16 个色标；只有 2 停靠点时用 op
的 `exponent`。其它着色/函数类型暂不产出 op。

## 平铺图案

`/P scn` 记录 `QwPdfRenderPattern`（bbox、XStep/YStep、Matrix、
PaintType），图案内容在图案空间解释一次并记为 op 区间；FILL/STROKE 的
`pattern_index` 指向图案表（-1 为纯色）。消费者按步距重复该区间并裁剪到
路径。PaintType 1（着色）与 PaintType 2（未着色）均支持：未着色图案把 `scn`
的颜色分量写成瓦片区间首个 `SET_FILL_COLOR`，重复平铺时按使用时的颜色绘制。

## 网格阴影

`sh` 对 ShadingType 4/5 产出 `MESH_GOURAUD`（kind 40）：显示列表带
`mesh_vertices`（位置 + RGB）与 `mesh_triangles`（索引）表，op 记录区间；
消费者按三角形做 Gouraud 插值。type 5 按 /VerticesPerRow 展开为格点三角形；
type 6（Coons）与 type 7（张量补丁）均按 6×6 采样细分为三角形。

## 回归基线

`pdfrenderdump` 把显示列表打印成规范化摘要（op kind/CTM/几何/文本/字体/
图像 media 与 FNV-1a 载荷哈希），`tests/pdf_render_golden.py` 与
`tests/golden/*.txt` 逐夹具对比。格式有意变更后用：

```powershell
$env:QW_UPDATE_GOLDEN = "1"
python tests/pdf_render_golden.py <pdfrenderdump> tests/data/pdf tests/golden
```
