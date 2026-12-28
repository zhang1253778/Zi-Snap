# AGENTS.md — Zi-Snap 工程与防重复实现铁律

你正在维护跨平台 Qt/C++ 截图工具 **Zi-Snap**（核心后端复用/对齐 SnowAir 架构，UI 层使用 Qt Widgets）。
在编写或修改任何代码前，必须严格遵守以下规则。

---

## 1. 强制“先查后写”工作流（Pre-flight Check）

在动手写任何新功能或修 Bug 之前，必须完成以下三步：
1. **必读地图**：先阅读 `docs/CAPABILITY_MAP.md`，确认该能力是否已有权威实现（SSOT）。
2. **全局检索**：使用搜索工具检查 `src/core/`、`src/platform/` 和 `src/ui/`（含 `src/ui/common/` 及各功能子目录）中是否已有相似函数或组件。
3. **复用优先**：
   - 若能力已存在，**必须直接复用**，禁止复制粘贴或在当前窗口写第二套实现。
   - 若能力已存在但耦合在某个具体窗口（如 `RegionOverlay`）中，**必须先将其抽离**到 `src/core/`、`src/ui/common/` 或对应功能域子目录，再让新旧两处调用方共同调用。
   - 若属于 SnowAir 原版能力（二维码、PDF/PPTX、拼图、离线模型管理等），在重写前必须先通过 `git log snowair-native-ref -- Native/` 检查历史原生实现是否可直接抽离纯 C++ 核心复用。

---

## 2. 架构分层红线（严格单向依赖）

`src/app` 是装配入口，可调用 `src/ui`、`src/core` 和 `src/platform`。`src/ui` 可调用核心服务和平台入口，`src/platform` 可调用 `src/core`。核心层不得反向依赖 UI、平台实现或应用入口。`src/internal` 只向核心与平台目标开放，测试可直接验证内部实现。

### `src/core/` 规则（`zisnap_core`）
- **严禁依赖 `Qt6::Widgets`**，严禁包含任何 `<QWidget>`、`<QDialog>`、`<QMessageBox>`、`<QFileDialog>`。
- 所有业务状态机、图像编解码、导出管线、坐标换算、图像编辑与标注模型、OCR/翻译调度、配置历史必须位于此层。
- 所有纯逻辑修改必须补充或更新 `tests/` 下的单元测试。

### `src/platform/` 规则（`zisnap_platform`）
- 实现 `src/core/platform/` 定义的采集函数和系统 OCR 接口，提供原生编码、热键和菜单栏等适配，以及录制工厂等装配入口。原生窗口和菜单适配可私有链接 `Qt6::Widgets`。
- 禁止在平台实现文件中重复编写跨平台通用业务（例如：Tesseract 回退与错误拼接必须在 `src/core/text/ocr_service.*` 统一处理）。

### `src/ui/` 规则（`zisnap_ui`）
- **仅允许**负责窗口布局、交互事件、信号槽转发和轻量视图状态。
- **明令禁止在 `src/ui/` 中直接出现以下实现**：
  1. 禁止直接调用 `QSaveFile`、`QImageWriter`、`QImageReader`、`QImage::save()` 或编写图片保存/解码代码（必须走 `ImageIO` / `ExportService`）。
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

---

## 5. 本机构建与发布红线（详见 `BUILD_RULES.md`）

每次进行本机编译打包或推送发版前，**必须无条件遵守 `BUILD_RULES.md` 的以下 4 条规定**：
1. **唯一存放目录**：本机所有构建出来的 `.app` **只能**放在 `/Users/code/Zi-Snap/build-local/` 中，禁止在 `build/`、桌面、`/Applications` 等其他任何位置生成副本。
2. **主程序只留 1 个**：目录内平时只保留一个主 App（`/Users/code/Zi-Snap/build-local/ZiSnap.app`），改完代码直接原地覆盖更新，不重复堆砌多版本。
3. **测试版放同目录、名加 `-test`**：若确需临时测试版对比验证，必须放在同一目录主 App 旁边并命名为带 `-test` 后缀（`/Users/code/Zi-Snap/build-local/ZiSnap-test.app`）。
4. **当前构建分工**：本机 Mac 仅做开发版调试；GitHub Actions 默认只构建并上传 Windows 的 `.exe` 安装版和 `.zip` 便携版（推 `v*` 标签或手动填 `release_tag` 自动覆盖 Release，不消耗 macOS 额度）。
