# 构建 Zi-Snap

Zi-Snap 支持 Apple 芯片 Mac（macOS 14 或更新版本）和 Windows x64。源码分布在 `src/core/`、`src/platform/`、`src/ui/` 和 `src/app/`，应用资源位于 `src/app/resources/`，GIF 编码器位于 `third_party/cgif/`。从仓库根目录使用 CMake 构建。启用测试时需要 Python 3 运行架构检查。

## 在 macOS 上开发

本地预设使用系统 Apple Clang 和 Command Line Tools。CMake、Ninja 和 Qt 放在仓库的 `.conda/envs/zisnap` 下。

本地构建与输出路径必须严格遵守 [BUILD_RULES.md](../BUILD_RULES.md)：所有本机 `.app` 产物仅输出到仓库根目录的 `build-local/` 下，平时只保留唯一的 `build-local/ZiSnap.app` 并原地覆盖更新。

本地 macOS 构建与安装使用钥匙串中的 `ZiSnap Local Dev` 证书和私钥。签名身份不可用时，流程会在覆盖应用包前报错。已有构建目录如果还缓存着旧的签名身份，重新配置时传入 `-DZISNAP_CODESIGN_IDENTITY="ZiSnap Local Dev"`。CI 发布使用独立的构建预设。

```sh
.conda/envs/zisnap/bin/cmake --preset macos-conda
.conda/envs/zisnap/bin/cmake --build --preset macos-conda
.conda/envs/zisnap/bin/ctest --preset macos-conda
open build-local/ZiSnap.app
```

若临时需要对比验证测试版，使用 `macos-conda-test` 预设，在主 App 旁生成 `build-local/ZiSnap-test.app`（不会在 `build/` 下生成 `.app` 副本）；验证完成后及时删除 `build-local/ZiSnap-test.app`：

```sh
.conda/envs/zisnap/bin/cmake --preset macos-conda-test
.conda/envs/zisnap/bin/cmake --build --preset macos-conda-test --target ZiSnap
open build-local/ZiSnap-test.app
```

CTest 使用 Qt 的离屏平台和合成截图，覆盖窗口吸附、高分屏裁切、截图工具栏、标注、长图拼接，以及 MP4、AVI 和 GIF 的导出重试。系统录屏权限和平台原生截图仍需在桌面会话中验证。

## 重新生成品牌资源

更新 `src/app/resources/icons/app/icon-1024.png` 或 `src/app/resources/icons/tray/menubar-template-512.png` 后，使用带 Qt Gui 与 ICO 图像插件的 Qt 环境离线重新生成派生图标资源。macOS Conda 环境的命令如下。

```sh
.conda/envs/zisnap/bin/cmake -S tools/brand_icons -B build/brand-icons -G Ninja \
  -DCMAKE_MAKE_PROGRAM="$PWD/.conda/envs/zisnap/bin/ninja" \
  -DCMAKE_PREFIX_PATH="$PWD/.conda/envs/zisnap"
.conda/envs/zisnap/bin/cmake --build build/brand-icons --target generate
```

在 Windows 上可使用常规 CMake 和 Qt 安装路径配置同一工具。`generate` 就地更新 35 份运行时 PNG 以及 `ZiSnap.ico`、`ZiSnap.icns`（macOS `.icns` 自动补充约 9% HIG 透明留白与柔和阴影），更新品牌时请将母版与派生资源一并提交。

## 获取 GitHub Actions 构建

向 `main` 提交 PR（忽略纯文档改动）、推送 `v*` 标签或手动运行 **Build and test Zi-Snap**，均会触发构建：
- 默认仅构建 **Windows x64**（PR 仅编译与测试，推送 `v*` 标签或手动勾选打包时产出 `Zi-Snap-windows-x64-setup.exe` 与 `Zi-Snap-windows-x64.zip`，并自动覆盖更新对应 GitHub Release，不触碰已有 macOS 资产）；
- **macOS arm64** 正式包与 **macOS ASan + UBSan** 检查保留在工作流中，按需通过 `workflow_dispatch` 选择 `platform: macos / all` 或勾选 `run_sanitizers` 触发。

| 包文件 | 说明 |
| --- | --- |
| `Zi-Snap-windows-x64-setup.exe` | Windows x64 安装版（Inno Setup） |
| `Zi-Snap-windows-x64.zip` | Windows x64 便携免安装版（保留目录结构运行 `bin/ZiSnap.exe`） |
| `Zi-Snap-macos-arm64.dmg` / `.zip` | Apple 芯片 Mac 正式包（按需在 Actions 中选择 `macos` 或 `all` 生成） |

CI 使用 Qt 6.8.3 并启用 Qt 缓存。Windows 使用 Visual Studio 2022 的 MSVC，附带 Qt 运行库、平台插件、JPEG 插件及 MSVC 运行库 DLL。macOS 使用 Apple Clang，部署目标为 macOS 14 或更新版本，产物使用临时签名供开发测试。正式的 macOS Developer ID 签名及公证属于独立发布步骤。
