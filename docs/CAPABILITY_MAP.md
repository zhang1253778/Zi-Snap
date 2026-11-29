# Zi-Snap 能力归属与唯一实现地图 (CAPABILITY_MAP)

> 本文件是 Zi-Snap 的**单一事实来源（Single Source of Truth）**。
> 任何能力只允许存在一个权威实现。新增、重构或迁移模块时，必须同步更新本表。

核心层私有链接 Qt Network，原生菜单和窗口适配在平台层私有使用 Qt Widgets。`zisnap.core` 在不链接 Qt Widgets 的情况下装载整个核心静态库。架构测试处理 C++ 续行后检查头文件与 API。`src/core/` 的 Qt 模块前缀仅允许 `QtCore/`、`QtGui/`、`QtNetwork/` 和 `QtConcurrent/`。`src/ui/` 禁止直接使用 Qt Network、图片编解码、配置和剪贴板，并在主题管理器之外仅允许明确标注的动态局部样式。第 1 节记录架构重构收口后的能力归属。

## 1. 核心能力唯一归属表

| 能力域 | 唯一权威实现 (SSOT) | 职责边界 | 允许调用方 | 严禁出现的重复反模式 | 状态 |
|---|---|---|---|---|---|
| **图片解码与文件过滤** | `src/core/imaging/image_io.{h,cpp}` | 按 EXIF 方向解码、统一打开和保存过滤器、PNG 原子写盘 | `src/ui/image_workspace`, `src/ui/settings_window`, `src/core/imaging/export_service` | 禁止在 Widget 内直接构造 `QImageReader` 或重复定义图片打开过滤器 | 已收口 |
| **图片导出与剪贴板** | `src/core/imaging/export_service.{h,cpp}` | 按图像的 `devicePixelRatio()` 缩放圆角、调用 `ImageIO` 写入 PNG、复制图片和文本、记录文件历史、刷新最近选区 | `src/ui/region_overlay`、`src/ui/image_workspace`、`src/ui/text_tools` | 禁止窗口自行写入 PNG 或直接访问剪贴板；送往 OCR/翻译的图像不得应用导出圆角 | 已收口 |
| **像素坐标换算与裁切** | `src/core/imaging/coordinate_mapper.{h,cpp}` | 统一逻辑坐标、原图像素和缩放预览之间的转换。整数预览裁切用精确整除，浮点边界修正舍入误差。边界向外取整并裁到原图 | `src/ui/region_overlay`、`src/ui/image_workspace`、`src/ui/widgets/annotation_canvas`、`src/core/annotation/annotation_document`、`src/core/capture/capture_session_controller` | 禁止各窗口重复编写缩放和像素边界取整公式 | 已收口 |
| **标注数据与渲染引擎** | `src/core/annotation/annotation_document.{h,cpp}`<br>`src/core/annotation/capture_annotation.{h,cpp}` | 文档统一维护图元、草稿、编号、马赛克取样、独立橡皮擦与手势撤销，合成保留原图物理尺寸与 DPR。`CaptureAnnotation` 渲染单个图元 | `src/ui/widgets/annotation_canvas` | 禁止窗口持有独立的标注状态、擦除或合成逻辑 | 已抽离 |
| **可复用标注画布控件** | `src/ui/widgets/annotation_canvas.{h,cpp}` | 复用 `CoordinateMapper` 统一视口映射，封装指针、文字输入、工具属性、撤销和预览绘制 | `src/ui/region_overlay`（截图与演示画布）、`src/ui/image_workspace`（普通图片与长图编辑） | 禁止为截图浮层、白板、编辑器分别实现标注交互 | 已抽离 |
| **主题与全局样式** | `src/ui/theme/theme_manager.{h,cpp}` | 使用 `CapturePreferences` 持久化的 `appearance/theme`，监听系统配色，向应用下发调色板和样式表，通过主题信号刷新图标 | `src/app/main`、所有 `src/ui/` 窗口 | 禁止各窗口独立解析主题或设置整窗样式。动态标注色板与文字对比背景使用 `// arch-guard: allow-dynamic-style` | 已收口 |
| **动作、菜单与热键注册** | `src/core/actions/action_registry.{h,cpp}` | 维护 `ActionId` 的菜单分组、显示名称、配置键和默认热键。八项全局热键包含默认留空的长截图和快捷翻译 | `src/app/main`、`src/core/config/capture_preferences`、`src/ui/settings_window`、`src/ui/region_overlay` | 禁止在托盘、Dock、热键注册和设置页分别硬编码功能清单 | 已收口 |
| **OCR 调度与回退** | `src/core/text/ocr_service.{h,cpp}`<br>`src/core/platform/ocr_backend.h` | 自动模式依次尝试原生 OCR 和 Tesseract，指定模式只调用所选引擎。Tesseract 枚举语言并限时验证所选模型的初始化。服务报告引擎状态、命中名称和失败原因，`CapturePreferences` 持久化偏好 | `src/ui/text_tools`、`src/ui/settings_window` | 禁止在原生后端或窗口中实现引擎选择和回退 | 已收口 |
| **翻译协议客户端** | `src/core/text/translation_service.{h,cpp}` | 持有 `QNetworkAccessManager`，负责 LibreTranslate URL 校验/持久化、JSON 构造、超时重定向、响应解析 | `src/ui/text_tools` | 禁止在 `src/ui/` 中发起任何 HTTP 请求或直接持有 `QNetworkAccessManager` | 已收口 |
| **采集与录制状态机** | `src/core/capture/capture_session_controller.{h,cpp}` | 定时采样与超时、逐帧裁切、录制时间戳与音轨协调、导出重试与放弃、长图自动滚动与拼接撤销。预览按控件像素尺寸缩放，原尺寸成品保留源 DPR。采集、滚动和录制后端通过回调注入 | `src/ui/capture_session` | 门禁禁止 UI 使用录制工厂、直接驱动 `LongImage` 或直接裁切。写入器具体类仅存在于实现文件 | 已抽离 |
| **录屏格式与媒体编码** | `src/core/capture/capture_media.{h,cpp}`<br>`src/platform/capture_recording.{h,cpp}`<br>`src/platform/macos/capture_media_macos.mm` | UI 和录制工厂共用 `supportedRecordingFormats()`。macOS 提供 MP4 和 GIF，其余构建提供 AVI 和 GIF。平台装配注入 `VideoRecording` 接口，具体类只在实现文件可见。`src/internal` 仅由核心和平台目标私有引入 | `src/ui/capture_session` 展示格式，`src/core/capture/capture_session_controller` 调用注入的写入器 | 禁止新增与编码工厂分离的平台格式清单 | 已收口 |
| **配置与文件历史存储** | `src/core/config/capture_preferences.{h,cpp}`<br>`src/core/config/capture_history.{h,cpp}` | 采集配置和最近选区的 `QSettings` 入口、历史记录存取（上限 100 条）、最近目录管理 | `src/core/`, `src/app/main`, `src/ui/` | 禁止窗口直接实例化 `QSettings` 读写键值 | 已收口 |

## 2. 工具分发与导出副作用矩阵（消除行为分叉基准）

| 触发路径 | 应用导出圆角 | 写入文件历史 | 更新 `lastSelection` | 遵循「保存后自动复制」 |
|---|---|---|---|---|
| 截图浮层 -> 直接保存 | 是 | 是 | 是 | 是 |
| 截图浮层 -> 直接复制 | 是 | 否 | 是 | N/A |
| 截图浮层 -> 贴图 / 编辑器 | 仅最终保存时按选项，不在交接时破坏原图 | 否 | 是（交接即视为有效选区） | 否 |
| 截图浮层 -> OCR / 截图翻译 | **否（必须传未圆角原图）** | 否 | 否 | 否 |
| 截图浮层 -> 长截图 / 录屏 | **否（只传选区坐标，不合成图片）** | 否 | 否 | 否 |
| 编辑器 / 贴图 / 长图 -> 保存 | 按导出选项统一控制 | 是 | 否 | 是 |
| 编辑器 -> 复制 | 否（合成当前标注，保留 DPR） | 否 | 否 | N/A |
| 编辑器 / 长图编辑 -> OCR | **否（合成当前标注，保留原图四角与 DPR）** | 否 | 否 | 否 |
| 演示画布 -> 保存 | 否 | 按配置决定 | 否 | 是 |

编辑器撤销优先回退未烘焙标注。裁剪、旋转和水平翻转前先合成当前标注，图像历史依次记录烘焙前原图和变换前合成图。第一次撤销恢复变换前的合成图，下一次撤销恢复烘焙前原图。保存、复制和 OCR 分别读取当前图像与未烘焙标注的合成结果。

## 3. SnowAir 原版能力迁移追踪

> 原版实现固定在 Git 标签 `snowair-native-ref`。迁移前可用 `git show snowair-native-ref:Native/Src/Util.cpp` 查看对应源码，优先提取可移植逻辑。

| 原版能力 | `snowair-native-ref` 源码路径 | 迁移策略 | 目标落点 | 当前状态 |
|---|---|---|---|---|
| 二维码识别 | `Native/Src/Util.cpp`（`Util::readCodes`，调用 ZXing）<br>`Native/Src/Win/WinCap.cpp`<br>`Native/Src/Tool/ToolQrcode.cpp` | 抽离纯 C++ 解码核心，Qt 仅做结果弹窗 | `src/core/vision/qrcode_service.*` | 待迁入 |
| PDF / PPTX 导出 | `Native/Src/Export/PdfWriter.cpp`<br>`Native/Src/Export/PptxWriter.cpp`<br>`Native/Src/Win/WinImageEdit.cpp` | 抽离文档生成核心，接入 `ExportService` | `src/core/imaging/document_exporter.*` | 待迁入 |
| 拼图与合并 | `Native/Src/Win/ImageEditCollage.cpp`<br>`Native/Src/Win/ImageEditMerge.cpp` | 抽离图像拼接算法，复用 `ImageIO` | `src/core/imaging/collage_service.*` | 待迁入 |
| 离线 OCR / 翻译模型管理 | `Native/Src/Ocr/OcrModelManager.cpp`<br>`Native/Src/Ocr/OcrRuntimeManager.cpp`<br>`Native/Src/Translate/TranslateModelManager.cpp`<br>`Native/Src/Win/WinSettingPlugins.cpp` | 抽离模型清单与路径管理，对接 `OcrService` | `src/core/text/model_manager.*` | 待迁入 |
| 插件宿主 / 更新检查 | `Native/Src/Plugin/PluginHost.cpp`<br>`Native/Src/Update.cpp` | 评估跨平台需求后决定是否迁入 | TBD | 待评估 |
