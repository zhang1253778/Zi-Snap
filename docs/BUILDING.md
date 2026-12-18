# 构建 Zi-Snap

Zi-Snap 支持 Apple 芯片 Mac（macOS 14 或更新版本）和 Windows x64。源码分布在 `src/core/`、`src/platform/`、`src/ui/` 和 `src/app/`，应用资源位于 `src/app/resources/`，GIF 编码器位于 `third_party/cgif/`。从仓库根目录使用 CMake 构建。启用测试时需要 Python 3 运行架构检查。

## 在 macOS 上开发

本地预设使用系统 Apple Clang 和 Command Line Tools。CMake、Ninja 和 Qt 放在仓库的 `.conda/envs/zisnap` 下。

本地 macOS 构建与安装使用钥匙串中的 `ZiSnap Local Dev` 证书和私钥。签名身份不可用时，流程会在覆盖应用包前报错。已有构建目录如果还缓存着旧的签名身份，重新配置时传入 `-DZISNAP_CODESIGN_IDENTITY="ZiSnap Local Dev"`。CI 发布使用独立的构建预设。

```sh
.conda/envs/zisnap/bin/cmake --preset macos-conda
.conda/envs/zisnap/bin/cmake --build --preset macos-conda
.conda/envs/zisnap/bin/ctest --preset macos-conda
open build/macos-conda/ZiSnap.app
```

CTest 使用 Qt 的离屏平台和合成截图，覆盖窗口吸附、高分屏裁切、截图工具栏、标注、长图拼接，以及 MP4、AVI 和 GIF 的导出重试。系统录屏权限和平台原生截图仍需在桌面会话中验证。

## 获取 GitHub Actions 构建

向 `main` 推送、提交面向 `main` 的 PR、推送 `v*` 标签或手动运行 **Build and test Zi-Snap**，均会触发构建。各任务在测试和包内平台插件、JPEG 读写检查通过后上传 ZIP，可以从该次运行的 **Artifacts** 下载。

| ZIP | 解压后的入口 |
| --- | --- |
| `Zi-Snap-macos-arm64.zip` | Apple 芯片 Mac 上打开 `ZiSnap.app` |
| `Zi-Snap-windows-x64.zip` | 保留解压后的目录结构，运行 `bin/ZiSnap.exe` |

CI 使用 Qt 6.8.3。macOS 使用 Apple Clang，部署目标为 macOS 14 或更新版本。Windows 使用 Visual Studio 2022 的 MSVC。包内附带 Qt 运行库、平台插件和 JPEG 插件。Windows 包也包含 MSVC 运行库 DLL。macOS 产物使用临时签名，供开发测试。正式的 GitHub Releases 和 macOS Developer ID 签名及公证属于独立发布步骤。
