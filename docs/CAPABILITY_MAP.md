# Zi-Snap 能力归属与唯一实现地图 (CAPABILITY_MAP)

> 本文件是 Zi-Snap 的**单一事实来源（Single Source of Truth）**。
> 任何能力只允许存在一个权威实现。新增、重构或迁移模块时，必须同步更新本表。

应用装配目标链接 UI、平台和核心，UI 调用核心和平台入口，平台依赖核心。核心层私有链接 Qt Network，平台层为原生窗口和菜单适配私有链接 Qt Widgets。`zisnap.core` 在不链接 Qt Widgets 的情况下装载整个核心静态库。架构测试处理 C++ 续行后检查头文件与 API，拦截核心相对路径包含 UI，以及 UI 相对路径包含 `src/internal`。`src/core/` 的 Qt 模块前缀仅允许 `QtCore/`、`QtGui/`、`QtNetwork/` 和 `QtConcurrent/`。`src/ui/` 禁止直接使用 Qt Network、图片编解码（包括 `QImage::save()`）、配置和剪贴板，并在主题管理器之外仅允许明确标注的动态局部样式。

## 1. 核心能力唯一归属表

| 能力域 | 唯一权威实现 (SSOT) | 职责边界 | 允许调用方 | 严禁出现的重复反模式 | 状态 |
|---|---|---|---|---|---|
| **图片解码与文件过滤** | `src/core/imaging/image_io.{h,cpp}` | 按 EXIF 方向解码、统一打开和保存过滤器、PNG 原子写盘 | `src/ui/image_workspace`, `src/ui/settings_window`, `src/core/imaging/export_service` | 禁止在 Widget 内直接构造 `QImageReader` 或重复定义图片打开过滤器 | 已收口 |
| **图片导出与剪贴板** | `src/core/imaging/export_service.{h,cpp}` | 按图像的 `devicePixelRatio()` 缩放圆角、调用 `ImageIO` 写入 PNG、复制图片和文本、记录文件历史、刷新最近选区 | `src/ui/region_overlay`、`src/ui/image_workspace`、`src/ui/text_tools` | 禁止窗口自行写入 PNG 或直接访问剪贴板；送往 OCR/翻译的图像不得应用导出圆角 | 已收口 |
| **像素坐标换算与裁切** | `src/core/imaging/coordinate_mapper.{h,cpp}` | 统一逻辑坐标、原图像素和缩放预览之间的转换。整数预览裁切用精确整除，浮点边界修正舍入误差。边界向外取整并裁到原图 | `RegionOverlay`、`AnnotationCanvas`、`ImageEditDocument`、`AnnotationDocument`、`CaptureSessionController`、Windows 屏幕采集适配 | 禁止各窗口和平台适配重复编写缩放和像素边界取整公式 | 已收口 |
| **标注数据与渲染引擎** | `src/core/annotation/annotation_document.{h,cpp}`<br>`src/core/annotation/capture_annotation.{h,cpp}` | 文档统一维护图元、草稿、编号、马赛克取样、独立橡皮擦与手势撤销，合成保留原图物理尺寸与 DPR。`CaptureAnnotation` 渲染单个图元 | `src/ui/widgets/annotation_canvas` | 禁止窗口持有独立的标注状态、擦除或合成逻辑 | 已抽离 |
| **可复用标注画布控件** | `src/ui/widgets/annotation_canvas.{h,cpp}` | 复用 `CoordinateMapper` 统一视口映射，封装指针、文字输入、工具属性、撤销和预览绘制 | `src/ui/region_overlay`（截图与演示画布）、`src/ui/image_workspace`（普通图片与长图编辑） | 禁止为截图浮层、白板、编辑器分别实现标注交互 | 已抽离 |
| **图像编辑与撤销** | `src/core/imaging/image_edit_document.{h,cpp}` | 管理底图，复用 `AnnotationDocument` 和 `CoordinateMapper` 统一裁剪、旋转、水平翻转、保留 DPR、烘焙标注和 12 个图像快照；优先撤销未烘焙标注 | `src/ui/image_workspace`（普通图片、贴图与长图） | 禁止编辑窗口管理图像历史或另建烘焙流程 | 已抽离 |
| **主题与全局样式** | `src/ui/theme/theme_manager.{h,cpp}` | 使用 `CapturePreferences` 持久化的 `appearance/theme`，监听系统配色，向应用下发调色板和样式表，通过主题信号刷新图标 | `src/app/main`、所有 `src/ui/` 窗口 | 禁止各窗口独立解析主题或设置整窗样式。动态标注色板与文字对比背景使用 `// arch-guard: allow-dynamic-style` | 已收口 |
| **动作、菜单与热键清单** | `src/core/actions/action_registry.{h,cpp}` | 维护 `ActionId` 的菜单分组、显示名称、配置键和默认热键，以及截图浮层快捷键与设置页说明。八项全局热键包含默认留空的长截图和快捷翻译 | `src/app/main`、`src/core/config/capture_preferences`、`src/ui/settings_window`、`src/ui/region_overlay` | 禁止在托盘、Dock、热键注册和设置页分别硬编码功能清单 | 已收口 |
| **OCR 调度与回退** | `src/core/text/ocr_service.{h,cpp}`<br>`src/core/platform/ocr_backend.h` | 自动模式依次尝试原生 OCR 和 Tesseract，指定模式只调用所选引擎。Tesseract 枚举语言并限时验证所选模型的初始化。服务报告引擎状态、命中名称和失败原因，`CapturePreferences` 持久化偏好 | `src/ui/text_tools`、`src/ui/settings_window` | 禁止在原生后端或窗口中实现引擎选择和回退 | 已收口 |
| **二维码识别** | `QrCodeService`，位于 `src/core/vision/qrcode_service.{h,cpp}`<br>`third_party/quirc/`（由核心私有链接） | 在后台扫描未应用导出圆角的源图；逐行复制灰度像素，支持单图多码。超长图分段识别，大图降采样通过 `CoordinateMapper` 映射回原图。结果包含 UTF-8 文本、安全 HTTP(S) 链接和原图物理像素四角；去抖与代际号丢弃过期结果 | `src/ui/region_overlay`（自动）、`src/ui/image_workspace`（手动）共用 `src/ui/widgets/qr_result_card` | 禁止窗口直接调用解码库、重复实现结果卡或将角标和卡片合成到图片 | 已收口 |
| **翻译协议客户端** | `src/core/text/translation_service.{h,cpp}` | 提供目标语言选项，持有 `QNetworkAccessManager`，负责 LibreTranslate URL 校验/持久化、JSON 构造、超时重定向、响应解析 | `src/ui/text_tools` | 禁止在 `src/ui/` 中发起 HTTP 请求或直接维护目标语言清单 | 已收口 |
| **采集与录制状态机** | `src/core/capture/capture_session_controller.{h,cpp}` | 定时采样与超时、逐帧裁切、录制时间戳与音轨协调、导出重试与放弃、长图自动滚动与拼接撤销。预览按控件像素尺寸缩放，原尺寸成品保留源 DPR。采集、滚动和录制后端通过回调注入 | `src/ui/capture_session` | 门禁禁止 UI 使用录制工厂、直接驱动 `LongImage` 或直接裁切。写入器具体类仅存在于实现文件 | 已抽离 |
| **滚动长图拼接** | `LongImage`，位于 `src/core/capture/capture_media.{h,cpp}` | 匹配连续帧重叠区域、处理固定页尾、保存上一段快照并生成预览与全尺寸图像 | `CaptureSessionController` | 禁止窗口直接驱动拼接；自由拼图及逐页文档合并采用各自的图像模型 | 已收口 |
| **录屏格式与媒体编码** | `src/core/capture/capture_media.{h,cpp}`<br>`src/platform/capture_recording.{h,cpp}`<br>`src/platform/macos/capture_media_macos.mm` | UI 和平台录制工厂共用 `supportedRecordingFormats()`。macOS 提供 MP4 和 GIF，其余构建提供 AVI 和 GIF。`createVideoRecording()` 由平台声明并注入 `VideoRecording`，具体类只在实现文件可见。`src/internal` 由核心和平台目标私有引入，测试可直接验证其实现 | `src/ui/capture_session` 展示格式，`src/core/capture/capture_session_controller` 调用注入的写入器 | 禁止新增与编码工厂分离的平台格式清单 | 已收口 |
| **原生屏幕与窗口适配** | `src/core/platform/screen_capture.h`<br>`src/platform/macos/screen_capture_macos.mm`<br>`src/platform/windows/screen_capture_windows.cpp` | 采集、焦点窗口和控件查找，查询权限、排除控制栏与投递滚动事件；原生坐标转换复用核心映射 | `src/app/main`、`src/ui/capture_session`、`src/ui/settings_window` | 禁止在 UI 和应用入口调用原生 API | 已收口 |
| **原生菜单、Dock、热键适配** | `src/platform/application_menu.h`<br>`src/platform/macos/menu_bar_macos.mm`<br>`src/platform/application_menu_qt.cpp`<br>`src/platform/global_shortcut.{h,cpp}` | 平台建立菜单栏或托盘、处理 Dock 重开与恢复原有 Carbon 处理器、注册系统热键；应用装配共用动作清单并响应回调 | `src/app/main` | 禁止应用入口持有系统事件处理器和原生类型 | 已收口 |
| **配置与文件历史存储** | `src/core/config/capture_preferences.{h,cpp}`<br>`src/core/config/capture_history.{h,cpp}` | 采集配置和最近选区的 `QSettings` 入口、历史记录存取（上限 100 条）、最近目录管理 | `src/core/`, `src/app/main`, `src/ui/` | 禁止窗口直接实例化 `QSettings` 读写键值 | 已收口 |

## 2. 工具分发与导出副作用矩阵（消除行为分叉基准）

| 触发路径 | 应用导出圆角 | 写入文件历史 | 更新 `lastSelection` | 遵循「保存后自动复制」 |
|---|---|---|---|---|
| 截图浮层 -> 直接保存 | 是 | 是 | 是 | 是 |
| 截图浮层 -> 直接复制 | 是 | 否 | 是 | N/A |
| 截图浮层 -> 贴图 / 编辑器 | 仅最终保存时按选项，不在交接时破坏原图 | 否 | 是（交接即视为有效选区） | 否 |
| 截图浮层 -> OCR / 截图翻译 | **否（必须传未圆角原图）** | 否 | 否 | 否 |
| 截图浮层 / 图片编辑器 -> 二维码识别 | **否（扫描源图，结果控件不参与任何图片合成）** | 否 | 否 | 否 |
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
| 二维码识别 | `Native/Src/quirc/*`<br>`Native/docs/二维码自动识别-设计存档.md` | 原样迁入纯 C quirc，只识别 QR。复用原版的去抖、代际号和独立显示层设计，以 Qt 实现角标与结果卡 | `third_party/quirc/`、`src/core/vision/qrcode_service.*`、`src/ui/widgets/qr_result_card.*` | 已迁入 |
| PDF / PPTX 导出 | `Native/Src/Export/PdfWriter.cpp`<br>`Native/Src/Export/PptxWriter.cpp`<br>`Native/Src/Win/WinImageEdit.cpp` | 抽离文档生成核心，接入 `ExportService` | `src/core/imaging/document_exporter.*` | 待迁入 |
| 拼图与合并 | `Native/Src/Win/ImageEditCollage.cpp`<br>`Native/Src/Win/ImageEditMerge.cpp` | 拼图提取多边形裁切及布局算法，合并独立建模图片页序；复用 `ImageIO` 和现有导出链路 | `src/core/imaging/collage_service.*`（拼图）、`src/core/imaging/document_exporter.*`（逐页导出） | 待迁入 |
| 离线 OCR / 翻译模型管理 | `Native/Src/Ocr/OcrModelManager.cpp`<br>`Native/Src/Ocr/OcrRuntimeManager.cpp`<br>`Native/Src/Translate/TranslateModelManager.cpp`<br>`Native/Src/Win/WinSettingPlugins.cpp` | 抽离模型清单与路径管理，对接 `OcrService` | `src/core/text/model_manager.*` | 待迁入 |
| 插件宿主 / 更新检查 | `Native/Src/Plugin/PluginHost.cpp`<br>`Native/Src/Update.cpp` | 评估跨平台需求后决定是否迁入 | TBD | 待评估 |
