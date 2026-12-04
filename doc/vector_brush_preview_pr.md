# Vector Brush Preview and Rasterization Consistency
# 矢量笔刷预览与栅格化结果一致性

## Proposed PR title / 建议的 PR 标题

**EN:** Match vector brush previews to rasterized vector output
**中文：** 使矢量笔刷预览与矢量栅格化结果保持一致

## Summary / 摘要

**EN:**
This change brings the interactive vector-brush preview closer to the output produced after a stroke is committed when **Visualize Vector as Raster** is enabled. It reuses the production rasterization setup for the in-progress stroke, synchronizes antialiasing with the existing rasterization preference, and shares track-to-stroke construction between preview and commit paths.

The change also corrects premultiplied-alpha handling for rasterized PLI images and adds a full-redraw fallback when a SceneViewer invalidation rectangle clips to an empty viewport region.

**中文：**
启用 **Visualize Vector as Raster（将矢量显示为栅格）** 时，本次修改让矢量笔刷的实时预览更接近笔画提交后的结果：正在绘制的笔画复用正式栅格化流程，抗锯齿设置与现有栅格化偏好同步，并由预览与提交路径共用轨迹到笔画的构造逻辑。

此外，本次修改校正了栅格化 PLI 图像的预乘 Alpha 处理，并在 SceneViewer 的失效区域裁剪后为空时增加全视口重绘兜底。

## Existing architecture and problem / 原有架构与问题

### Brush input and stroke construction / 笔刷输入与笔画构造

**EN:**
Mouse and tablet input are accumulated by `TInputManager` into tracks. `ToonzVectorBrushTool::inputPaintTracks()` feeds those points to `StrokeGenerator`, which maintains the geometry used while drawing.

Before this change, the interactive path in `ToonzVectorBrushTool::draw()` displayed the generator's fragments directly. The commit path in `inputSetBusy()` separately filtered the points, generated a `TStroke`, applied its style and outline options, and applied loop and Auto Close behavior. These paths therefore did not render the same representation with the same settings.

**中文：**
鼠标和数位板输入由 `TInputManager` 累积为轨迹；`ToonzVectorBrushTool::inputPaintTracks()` 再将轨迹点交给 `StrokeGenerator`，由它维护绘制过程中的几何形状。

修改前，`ToonzVectorBrushTool::draw()` 的实时预览直接绘制生成器中的片段；而 `inputSetBusy()` 的提交路径会单独过滤轨迹点、生成 `TStroke`、应用样式和描边选项，并处理闭环与 Auto Close。因此，预览和提交并非使用相同表示和设置进行渲染。

### Final vector-to-raster output / 最终矢量转栅格输出

**EN:**
When vector levels are rasterized for display, `ImageRasterizer::build()` converts the vector image to camera-pixel bounds, renders it with production `TVectorRenderData` settings into an OpenGL framebuffer, and returns a raster image. The interactive brush preview did not use this camera-pixel rasterization path, so its apparent pixel size and edge quality could differ from the committed result.

The rasterization bounds, render-data setup, and framebuffer lifecycle were also implemented locally in the final rasterizer. There was no shared helper for an interactive caller to use.

**中文：**
矢量层级以栅格方式显示时，`ImageRasterizer::build()` 会将矢量图像边界转换到摄影机像素网格，使用正式的 `TVectorRenderData` 设置在 OpenGL framebuffer 中绘制，并返回栅格图像。实时笔刷预览没有走这条摄影机像素栅格化路径，因此预览的像素尺寸和边缘质量可能与提交后的结果不同。

原先，像素边界计算、渲染数据设置和 framebuffer 生命周期都由最终栅格化流程自行管理，交互预览没有可复用的共享辅助逻辑。

### Memory behavior assessment / 内存行为评估

**EN:**
The original rasterizer already used a static framebuffer, but its `bboxChanged` flag was never reset, so it recreated that framebuffer on each rasterization build. The new helper reuses one framebuffer per OpenGL context. This changes the lifetime and can retain GPU memory after a render; the follow-up memory fix bounds the reusable cache to 8 Mi pixels (about 32 MiB for an RGBA8 color buffer, excluding driver overhead). This cache is context-scoped, not frame-scoped.

The original onion-skin path also retained a static one-byte-per-pixel `matteChan` buffer. This change added a static four-byte-per-pixel `premultipliedPixels` buffer for rasterized PLI onion-skin restoration. Before the follow-up cap, that added buffer could retain the largest image encountered while onion skin was active. It now reuses at most 4 Mi pixels (about 16 MiB); larger backups are temporary and released after drawing.

These are real memory-retention risks introduced or expanded by this change, but they do not prove that they account for all of the reported growth. No runtime memory profile was captured. Drawing on one frame does not eliminate these allocations because the framebuffer is per OpenGL context and the scratch buffer is sized by the raster being drawn, not by the number of frames.

**中文：**
原有栅格器已经使用静态 framebuffer，但 `bboxChanged` 标志从未重置，因此每次构建栅格结果时都会重新创建 framebuffer。本次新增的辅助类改为每个 OpenGL context 复用一个 framebuffer，改变了资源生命周期，可能在绘制结束后继续占用显存。后续内存修复将可复用缓存限制为 8 Mi 像素（RGBA8 颜色缓冲约 32 MiB，不包括驱动额外开销）。该缓存按 context 管理，而不是按帧管理。

原有洋葱皮路径也会保留一个每像素 1 字节的静态 `matteChan` 缓冲区。本次修改新增了用于恢复栅格化 PLI 洋葱皮像素的静态 `premultipliedPixels` 缓冲区，每像素 4 字节。在后续限制加入前，它可能会保留洋葱皮绘制期间遇到的最大图像缓冲区。现在可复用部分最多为 4 Mi 像素（约 16 MiB）；更大的备份会使用绘制后释放的临时内存。

这些是本次改动引入或扩大的真实内存保留风险，但不足以证明它们解释了所有已观察到的内存增长；目前没有运行时内存剖析数据。只在单帧绘制并不能排除这些分配，因为 framebuffer 按 OpenGL context 管理，临时像素缓冲区则按正在绘制的栅格尺寸分配，而非按帧数分配。

### Alpha and repaint behavior / Alpha 与重绘行为

**EN:**
Rasterized vector output is premultiplied before compositing. The raster-image display path explicitly recognized Toonz raster levels as premultiplied, but did not make the equivalent distinction for rasterized PLI output. Onion-skin opacity handling also only adjusted the alpha channel for non-premultiplied sources.

Separately, a local invalidation rectangle can become empty after clipping to the viewer. Passing an empty scissor region through a partial redraw can leave the viewer without the intended repaint.

**中文：**
栅格化矢量输出在合成前使用预乘 Alpha。栅格图像显示路径会明确将 Toonz 栅格层级识别为预乘数据，但没有对栅格化 PLI 做相同处理；洋葱皮的不透明度处理也只调整了非预乘图像的 Alpha 通道。

另外，局部失效区域经过视口裁剪后可能变为空区域。如果局部重绘继续使用空 scissor 区域，视口可能无法得到预期的重绘。

## Changes and implementation / 改动内容与实现方式

### 1. Shared rasterization foundation / 1. 建立共享栅格化基础

**EN:**
Added `TVectorRasterizer` in `toonzlib` to centralize:

- Conversion of world-space bounds to camera-pixel bounds, including even dimensions and optional pixel padding.
- Raster-size calculation and production `TVectorRenderData` setup.
- A framebuffer cache owned by the current OpenGL context, capped at 8 Mi pixels; larger renders use a temporary framebuffer that is released after rendering.
- Temporary framebuffer rendering with viewport, projection, model-view, and GL attribute state restoration.

`ImageRasterizer::build()` now uses this helper instead of maintaining its own bounds and framebuffer setup. The helper also gives the interactive brush preview a way to use the same camera grid and production rendering configuration.

**中文：**
在 `toonzlib` 中新增 `TVectorRasterizer`，统一负责：

- 将世界坐标边界转换为摄影机像素边界，处理偶数尺寸和可选像素扩边。
- 计算栅格尺寸并构造正式渲染使用的 `TVectorRenderData`。
- 管理按当前 OpenGL context 持有的 framebuffer 缓存，缓存上限为 8 Mi 像素；更大的栅格使用绘制结束后释放的临时 framebuffer。
- 在临时 framebuffer 中绘制，同时恢复 viewport、投影矩阵、模型视图矩阵和 GL 属性状态。

`ImageRasterizer::build()` 现在复用该辅助类，不再自行维护边界和 framebuffer 设置。交互式笔刷预览也因此能够使用相同的摄影机像素网格和正式渲染配置。

### 2. Raster output alpha and antialiasing / 2. 栅格输出的 Alpha 与抗锯齿

**EN:**

- Rasterized PLI images are identified as premultiplied sources when composited by `OpenGlPainter`.
- During onion-skin rendering, premultiplied RGB and alpha channels are scaled together and the original pixels are restored afterward.
- Retained onion-skin scratch buffers are capped at 4 Mi pixels; larger images use temporary buffers released after drawing.
- Vector-brush style rendering now honors `TVectorRenderData::m_antiAliasing`, using the aliased stroke path when antialiasing is disabled.

These changes make the rasterized output's alpha and antialiasing behavior consistent with the production render settings used by the preview.

**中文：**

- `OpenGlPainter` 合成栅格化 PLI 图像时，将其识别为预乘 Alpha 来源。
- 绘制洋葱皮时同步缩放预乘 RGB 和 Alpha 通道，绘制后恢复原始像素。
- 长期复用的洋葱皮临时缓存上限为 4 Mi 像素；更大的图像使用绘制结束后释放的临时缓冲区。
- 矢量笔刷样式现在遵循 `TVectorRenderData::m_antiAliasing`；关闭抗锯齿时使用无抗锯齿的笔画绘制路径。

这些改动使栅格输出的 Alpha 和抗锯齿行为与预览采用的正式渲染设置保持一致。

### 3. Interactive brush preview parity / 3. 交互式笔刷预览对齐

**EN:**
`ToonzVectorBrushTool::makeStrokeFromTrack()` now owns the common track-to-stroke work used by both preview and commit:

- Copies and filters the track, then creates the `TStroke` using the existing accuracy-derived error.
- Applies style, cap, join, miter, and Trail pattern options.
- Preserves the special committed Trail click-stamp behavior.
- Applies self-loop and Auto Close processing only when the stroke is final.

For rasterized PLI editing, the in-progress stroke is rendered to a framebuffer at the current camera DPI using `TVectorRasterizer`, then composited back into the viewer with premultiplied-alpha blending. The preview takes its antialiasing setting from the existing rasterization preference. `TInputManager`'s fragment preview also receives that AA choice.

Non-rasterized editing continues to draw the generated vector stroke directly. Path and spline cases retain their existing specialized preview behavior.

Auto Close is deferred for the in-progress stroke; finalization and completed Frame Range previews still apply it. This avoids displaying a changing closure edge during input. The behavior needs manual confirmation, particularly for residual marks while drawing with Auto Close enabled.

**中文：**
新增 `ToonzVectorBrushTool::makeStrokeFromTrack()`，统一预览与提交共用的轨迹到笔画构造过程：

- 复制并过滤轨迹，使用现有由精度设置计算出的误差生成 `TStroke`。
- 应用样式、端点、连接、斜接以及 Trail 图案选项。
- 保留提交 Trail 单击笔迹时的特殊印章行为。
- 仅在笔画最终化时应用自闭环和 Auto Close。

栅格化 PLI 编辑期间，实时笔画会通过 `TVectorRasterizer` 按当前摄影机 DPI 绘制到 framebuffer，再以预乘 Alpha 混合回视口。预览抗锯齿设置取自现有栅格化偏好；`TInputManager` 的片段预览也会收到相同的 AA 设置。

非栅格化编辑仍直接绘制生成的矢量笔画；Path 和 spline 路径继续使用各自的专用预览行为。

绘制过程中延后执行 Auto Close；笔画最终化和已完成的 Frame Range 预览仍会执行 Auto Close。这样可以避免输入过程中闭合边不断变化。该行为仍需手工确认，尤其需要检查启用 Auto Close 时是否还会留下残影。

### 4. SceneViewer empty-clip fallback / 4. SceneViewer 空裁剪区域兜底

**EN:**
When the invalidated region has no intersection with the viewer, `GLInvalidateRect()` now clears the partial clip and proceeds with a full viewer update. The scissor setup explicitly disables stale scissor state for a full redraw, and the draw setup also treats an empty computed clip as a full-redraw request.

This is a defensive fix for the reported disappearance during release outside both the stroke bounding box and the canvas. It has not yet been confirmed as the root cause or visually verified against that reproduction.

**中文：**
失效区域与视口没有交集时，`GLInvalidateRect()` 现在会清除局部裁剪状态并继续请求完整视口更新。全量重绘时，scissor 设置会明确关闭遗留的 scissor 状态；绘制初始化也会将计算得到的空裁剪区域视为全量重绘请求。

这是针对“在笔画 BBox 和画布之外松开鼠标时内容消失”问题所加的防御性修复。目前尚未确认它就是根因，也尚未通过对应复现步骤进行视觉验证。

## Commit sequence / 提交顺序

**EN:** The commits are ordered so that shared infrastructure precedes its consumers.
**中文：** 按依赖顺序提交，先提交共享基础设施，再提交使用它的改动。

1. `8b37e2e00` — Share vector rasterization setup / 共享矢量栅格化设置
2. `b2dee86d5` — Honor rasterized vector alpha and antialiasing / 遵循栅格矢量的 Alpha 与抗锯齿设置
3. `38d29ec03` — Match vector brush preview to rasterized output / 使矢量笔刷预览匹配栅格化结果
4. `97595db04` — Handle offscreen SceneViewer invalidation / 处理视口外的 SceneViewer 失效区域
5. `edf73e82f` — Bound vector rasterization scratch memory / 限制矢量栅格化临时内存

## Validation / 验证

**EN:**

- `git diff --check` passed before committing and for each staged change group.
- `cmake --build toonz\build --config RelWithDebInfo --target OpenToonz --parallel 4` passed after bounding the rasterization and onion-skin caches.
- No manual UI verification has been completed for this PR.

**中文：**

- 提交前及每组暂存改动的 `git diff --check` 均通过。
- 限制栅格化和洋葱皮缓存后，`cmake --build toonz\build --config RelWithDebInfo --target OpenToonz --parallel 4` 构建通过。
- 本 PR 尚未完成界面手工验证。

## Manual verification checklist / 手工验证清单

1. **EN:** Enable **Visualize Vector as Raster**, draw with the vector brush, and compare the live preview with the committed stroke at different camera DPIs and zoom levels.
   **中文：** 启用 **Visualize Vector as Raster**，使用矢量笔刷绘制，并在不同摄影机 DPI 和缩放倍率下比较实时预览与提交后的笔画。
2. **EN:** Toggle the rasterization antialiasing preference and confirm the preview follows it.
   **中文：** 切换栅格化抗锯齿偏好，确认预览随设置启用或关闭抗锯齿。
3. **EN:** Check semi-transparent edges for dark/black contamination, including onion-skin display at different opacity settings.
   **中文：** 检查半透明边缘是否混入黑色，包括不同不透明度下的洋葱皮显示。
4. **EN:** Draw with Auto Close enabled and check for residual marks during movement; confirm the committed stroke still receives the expected closure.
   **中文：** 启用 Auto Close 绘制，检查移动过程中是否留下残影，并确认提交后的笔画仍按预期闭合。
5. **EN:** Draw beyond the stroke bounding box, move outside the canvas, and release. Confirm existing and in-progress vector-level content remains visible.
   **中文：** 绘制超出笔画 BBox 后移出画布再松开鼠标，确认已有内容和正在绘制的内容仍保持可见。
6. **EN:** Confirm non-rasterized vector editing, spline editing, and Path preview retain their expected behavior.
   **中文：** 确认非栅格化矢量编辑、spline 编辑和 Path 预览仍保持预期行为。

## Scope and known limitations / 范围与已知限制

**EN:**

- This change does not attempt to solve the reported preview jitter or guarantee exact pixel-for-pixel equality between the live and committed stroke.
- The proposed turn-point retention change to the simplification step was explicitly reverted; the existing distance-based simplification remains unchanged.
- The SceneViewer fallback is a defensive repaint change and still requires reproduction-based UI testing.

**中文：**

- 本次改动不处理已反馈的预览抖动，也不保证实时预览与最终笔画逐像素完全一致。
- 用户要求撤回的“简化时保留转向点”改动已明确撤销；当前仍使用原有基于距离阈值的简化逻辑。
- SceneViewer 的兜底属于防御性重绘改动，仍需通过实际复现步骤进行界面测试。

## Future architecture direction / 后续架构方向

**EN:**
The current `ImageRasterizer::build()` path rasterizes an already-drawn vector level into an image covering its bounding box. As that box grows, rebuilding or updating the full raster image can be expensive and make drawing feel slow. The new `TVectorRasterizer` helper and brush-preview framebuffer path improve reuse and preview parity, but they do not unify the display backend decision; the preview still performs an ad-hoc raster pass.

The longer-term direction is to expose one vector-display interface that selects either vector drawing or rasterized drawing, while submitting the rasterization work as OpenGL rendering commands. This should avoid first calculating a maximum-BBox raster image as an intermediate for display. A separate design should determine how view bounds, clipping, AA, alpha compositing, and caching fit into that interface. This is intentionally outside the current PR.

**中文：**
当前 `ImageRasterizer::build()` 路径会把已经绘制的矢量层栅格化为覆盖其 BBox 的图像。随着 BBox 扩大，重新构建或更新整张栅格图像可能开销很大，造成绘制卡顿。新增的 `TVectorRasterizer` 辅助类和笔刷预览 framebuffer 路径改善了代码复用及预览一致性，但尚未统一显示后端的选择；预览仍然采用临时栅格化流程。

更长期的方向是提供统一的矢量显示接口，由该接口选择矢量绘制或栅格化绘制，并将栅格化工作作为 OpenGL 渲染指令提交。这样可以避免先计算覆盖最大 BBox 的栅格图像，再将其作为显示中间结果。后续需要另行设计视口边界、裁剪、抗锯齿、Alpha 合成和缓存如何纳入该接口。本方向明确不属于当前 PR。
