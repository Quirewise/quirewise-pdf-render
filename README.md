# quirewise-pdf-render

PDF 内容流 → **版本化显示列表**（M1，v1 子集）。

v1 覆盖路径与图形状态：

- `q/Q`、`cm`、`w`、`RG/rg/G/g/K/k`；
- `m/l/c/v/y/h/re`（`v`/`y` 归一化为三次曲线）；
- `f/F/f*`、`S/s`、`B/b/B*/b*`、`W/W*`、`n`；
- 每条路径/几何 op 记录当时的 CTM；
- v2 追加 TEXT（字符串表 + 字体/大小/颜色/基线原点）与 IMAGE（图像表，
  载荷来自 view 的 run 快照）op，排在路径 op 之后（v2 已知限制）。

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
