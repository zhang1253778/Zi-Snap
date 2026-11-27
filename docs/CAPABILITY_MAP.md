# Zi-Snap 能力归属与唯一实现地图 (CAPABILITY_MAP)

> 本文件是 Zi-Snap 的**单一事实来源（Single Source of Truth）**。
> 任何能力只允许存在一个权威实现。新增、重构或迁移模块时，必须同步更新本表。

Step 1 已接通 `zisnap_core`、`zisnap_platform` 和 `zisnap_ui`。核心层私有链接 Qt Network，原生菜单和窗口适配在平台层私有使用 Qt Widgets。架构测试目前扫描 `ui/` 中的 `QSaveFile` 和 `QImageReader`。表中标为「待抽离」的条目保留后续阶段的目标路径。

## 1. 核心能力唯一归属表

| 能力域 | 唯一权威实现 (SSOT) | 职责边界 | 允许调用方 | 严禁出现的重复反模式 |
|---|---|---|---|---|
| **图片解码与文件过滤** | `core/imaging/image_io.{h,cpp}` | 按 EXIF 方向解码、统一打开和保存过滤器、PNG 原子写盘 | `ui/image_workspace`, `ui/settings_window`, `core/imaging/export_service` | 禁止在 Widget 内直接构造 `QImageReader` 或重复定义图片打开过滤器 |
| **图片导出与保存管线** | `core/imaging/export_service.{h,cpp}` | 应用导出圆角、调用 `ImageIO` 写入 PNG、按配置自动复制图片、记录文件历史、刷新最近选区 | `ui/region_overlay`, `ui/image_workspace` | 禁止窗口自行调用 `QSaveFile` 保存 PNG；送往 OCR/翻译的图像不得应用导出圆角 |
| **像素坐标换算与裁切** | `core/imaging/coordinate_mapper.{h,cpp}`（待抽离） | 逻辑选区/屏幕全局坐标/预览坐标 -> 原图像素矩形的统一换算与边界对齐 | `ui/region_overlay`, `core/capture`, `ui/image_workspace` | 禁止各窗口重复编写 `dpr` 和 `floor/ceil` 裁切公式 |
| **标注数据与渲染引擎** | `core/annotation/capture_annotation.{h,cpp}`<br>`core/annotation/annotation_document.{h,cpp}`（待抽离） | 标注图元模型、编号、独立橡皮擦宽度、马赛克取样、撤销栈、成品合成 | 当前为 `ui/region_overlay`，后续为 `ui/widgets/annotation_canvas` | 禁止将标注状态与合成逻辑写死在 `RegionOverlay` 中 |
| **可复用标注画布控件** | `ui/widgets/annotation_canvas.{h,cpp}`（待抽离） | 标注交互事件、属性栏联动、渲染呈现 | `ui/region_overlay`, `ui/image_workspace` | 禁止为截图浮层、白板、编辑器分别实现标注绘制 |
| **主题与全局样式** | `ui/theme/theme_manager.{h,cpp}`（待抽离） | 读取 `appearance/theme`、监听系统深浅色变化、统一向 `qApp` 下发样式表与图标着色 | `app/main`, 所有 `ui/` 窗口 | 禁止各窗口独立读取主题配置或各自编写整窗 `setStyleSheet` |
| **动作、菜单与热键注册** | `core/actions/action_registry.{h,cpp}`（待抽离） | 维护全部 `ActionId` 元数据（名称、默认热键、是否支持全局热键、能力开关） | `app/main`, `ui/settings_window`, `ui/region_overlay` | 禁止在菜单、热键注册、设置页分别硬编码功能清单 |
| **OCR 调度与回退** | 当前由 `platform/macos/text_ocr_macos.mm` 和 `platform/text_ocr.cpp` 调用 `core/text/text_ocr_tesseract.cpp`<br>`core/text/ocr_service.{h,cpp}`（待抽离） | 统一执行「平台原生 OCR -> Tesseract 回退」、合并错误日志、暴露引擎可用性与当前命中引擎 | `ui/text_tools`, `ui/settings_window` | 禁止新增一套 Tesseract 回退流程 |
| **翻译协议客户端** | `core/text/translation_service.{h,cpp}` | 持有 `QNetworkAccessManager`，负责 LibreTranslate URL 校验/持久化、JSON 构造、超时重定向、响应解析 | `ui/text_tools` | 禁止在 `ui/` 中发起任何 HTTP 请求或直接持有 `QNetworkAccessManager` |
| **采集与录制状态机** | 当前为 `ui/capture_session.cpp`<br>`core/capture/capture_session_controller.{h,cpp}`（待抽离） | 采样定时器、逐帧裁切、音轨同步、自动滚动、长图拼接调用、导出重试状态机 | `ui/capture_session` | 禁止新增与控制窗布局混写的定时采样和编码重试逻辑 |
| **录屏格式与媒体编码** | `core/capture/capture_media.{h,cpp}`<br>`platform/capture_recording.cpp`<br>`platform/macos/capture_media_macos.mm` | 执行 GIF/AVI/MP4 编码。由后端公布平台支持格式列表待后续阶段收口 | `ui/capture_session` | 禁止新增与编码工厂分离的平台格式清单 |
| **配置与文件历史存储** | `core/config/capture_preferences.{h,cpp}`<br>`core/config/capture_history.{h,cpp}` | 采集配置和最近选区的 `QSettings` 入口、历史记录存取（上限 100 条）、最近目录管理 | `core/`, `app/main`, `ui/` | 禁止窗口直接实例化 `QSettings` 读写键值 |

## 2. 工具分发与导出副作用矩阵（消除行为分叉基准）

| 触发路径 | 应用导出圆角 | 写入文件历史 | 更新 `lastSelection` | 遵循「保存后自动复制」 |
|---|---|---|---|---|
| 截图浮层 -> 直接保存 | 是 | 是 | 是 | 是 |
| 截图浮层 -> 直接复制 | 是 | 否 | 是 | N/A |
| 截图浮层 -> 贴图 / 编辑器 | 仅最终保存时按选项，不在交接时破坏原图 | 否 | 是（交接即视为有效选区） | 否 |
| 截图浮层 -> OCR / 截图翻译 | **否（必须传未圆角原图）** | 否 | 否 | 否 |
| 截图浮层 -> 长截图 / 录屏 | **否（只传选区坐标，不合成图片）** | 否 | 否 | 否 |
| 编辑器 / 贴图 / 长图 -> 保存 | 按导出选项统一控制 | 是 | 否 | 是 |
| 演示画布 -> 保存 | 否 | 按配置决定 | 否 | 是 |

## 3. SnowAir 原版（Git 历史 `Native/`）能力迁移追踪

> 在实现以下能力前，**必须先检查 Git 历史中 `Native/` 的原版实现**，优先提取纯 C++ 算法进入 `core/`，禁止无视原版直接从零造轮子。

| 原版能力 | Git 历史状态 | 迁移策略 | 目标落点 | 当前状态 |
|---|---|---|---|---|
| 二维码识别 | 存在于历史 `Native/` | 抽离纯 C++ 解码核心，Qt 仅做结果弹窗 | `core/vision/qrcode_service.*` | 待迁入 |
| PDF / PPTX 导出 | 存在于历史 `Native/` | 抽离文档生成核心，接入 `ExportService` | `core/imaging/document_exporter.*` | 待迁入 |
| 拼图与合并 | 存在于历史 `Native/` | 抽离图像拼接算法，复用 `ImageIO` | `core/imaging/collage_service.*` | 待迁入 |
| 离线 OCR / 翻译模型管理 | 存在于历史 `Native/` | 抽离模型清单与路径管理，对接 `OcrService` | `core/text/model_manager.*` | 待迁入 |
| 插件宿主 / 更新检查 | 存在于历史 `Native/` | 评估跨平台需求后决定是否迁入 | TBD | 待评估 |
