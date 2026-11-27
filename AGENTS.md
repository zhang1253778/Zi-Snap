# AGENTS.md — Zi-Snap 工程与防重复实现铁律

你正在维护跨平台 Qt/C++ 截图工具 **Zi-Snap**（核心后端复用/对齐 SnowAir 架构，UI 层使用 Qt Widgets）。
在编写或修改任何代码前，必须严格遵守以下规则。

---

## 1. 强制“先查后写”工作流（Pre-flight Check）

在动手写任何新功能或修 Bug 之前，必须完成以下三步：
1. **必读地图**：先阅读 `docs/CAPABILITY_MAP.md`，确认该能力是否已有权威实现（SSOT）。
2. **全局检索**：使用搜索工具检查 `src/core/`、`src/platform/` 和 `src/ui/widgets/` 中是否已有相似函数或组件。
3. **复用优先**：
   - 若能力已存在，**必须直接复用**，禁止复制粘贴或在当前窗口写第二套实现。
   - 若能力已存在但耦合在某个具体窗口（如 `RegionOverlay`）中，**必须先将其抽离**到 `src/core/` 或 `src/ui/widgets/`，再让新旧两处调用方共同调用。
   - 若属于 SnowAir 原版能力（二维码、PDF/PPTX、拼图、离线模型管理等），在重写前必须先通过 `git log snowair-native-ref -- Native/` 检查历史原生实现是否可直接抽离纯 C++ 核心复用。

---

## 2. 架构分层红线（严格单向依赖）

依赖方向仅允许：`src/app` → `src/ui` → (`src/core`, `src/platform`)，`src/platform` → `src/core`。

### `src/core/` 规则（`zisnap_core`）
- **严禁依赖 `Qt6::Widgets`**，严禁包含任何 `<QWidget>`、`<QDialog>`、`<QMessageBox>`、`<QFileDialog>`。
- 所有业务状态机、图像编解码、导出管线、坐标换算、标注模型、OCR/翻译调度、配置历史必须位于此层。
- 所有纯逻辑修改必须补充或更新 `tests/` 下的单元测试。

### `src/platform/` 规则（`zisnap_platform`）
- 仅实现 `src/core/platform/` 定义的纯虚接口（屏幕采集、系统 OCR、原生音视频编码、全局热键、菜单栏适配）。
- 禁止在平台实现文件中重复编写跨平台通用业务（例如：Tesseract 回退与错误拼接必须在 `src/core/text/ocr_service.*` 统一处理）。

### `src/ui/` 规则（`zisnap_ui`）
- **仅允许**负责窗口布局、交互事件、信号槽转发和轻量视图状态。
- **明令禁止在 `src/ui/` 中直接出现以下实现**：
  1. 禁止直接调用 `QSaveFile`、`QImageWriter`、`QImageReader` 或编写图片保存/解码代码（必须走 `ImageIO` / `ExportService`）。
  2. 禁止直接发起 HTTP 请求或持有 `QNetworkAccessManager`（必须走 `TranslationService`）。
  3. 禁止直接实例化 `QSettings` 读写配置（必须走 `CapturePreferences` / `CaptureHistory`）。
  4. 禁止手写 `dpr` 与选区到原图像素的裁切换算（必须走 `CoordinateMapper`）。
  5. 禁止各窗口独立解析主题或编写整窗 `setStyleSheet()`（必须统一接入 `ThemeManager`；仅极少数动态色块允许单行样式且需标注 `// arch-guard: allow-dynamic-style`）。
  6. 禁止 UI 下拉框/菜单自己维护与后端分离的功能清单或平台格式清单（必须向 `ActionRegistry` / `CaptureMedia` 查询）。

---

## 3. 已知反模式禁区（历史踩坑记录）

以下问题曾在本仓库出现过，严禁再次引入：
- **禁止为不同窗口写两套保存逻辑**：截图浮层、编辑器、贴图、长图保存必须走同一个 `ExportService`，按 `ExportContext` 参数区分副作用。
- **禁止在工具分发前做无用合成**：分发到长截图、录屏时只传递选区坐标，不得提前合成标注和圆角图；分发到 OCR/翻译时不得应用「导出圆角」。
- **禁止新增未接入主题的新窗口**：所有新建窗口/对话框必须默认遵循 `ThemeManager`。
- **禁止工具属性串扰**：如橡皮擦等独立工具不得覆写画笔/形状共用的线宽或颜色状态。

---

## 4. 变更完成后的必做检查（Definition of Done）

每次提交代码修改后，必须完成：
1. 运行完整构建与 `ctest --output-on-failure`（包含架构门禁测试 `arch_guard_test`），确保零失败。
2. 如新增、移动了服务类或公共组件，同步更新 `docs/CAPABILITY_MAP.md`。
3. 在最终回复中简要列出：**复用了哪些现有模块、是否抽离了公共能力、以及测试运行结果**。
