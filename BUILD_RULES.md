# Zi-Snap 构建与发布必须遵守的注意事项

本文件约定本机调试构建与 GitHub Actions 发布的强制规范，**所有本机构建、测试与发版操作均须严格遵守**。

---

## 1. 唯一的本机 App 存放目录

本机所有构建出来的 `.app` **只能**放在 `/Users/code/Zi-Snap/build-local/` 里面，**严禁**在 `build/`、桌面、`/Applications` 或其他任何位置再生成 `ZiSnap.app` 副本。

## 2. 主程序只留 1 个

`/Users/code/Zi-Snap/build-local/` 目录里平时只保留 **1 个主 App**（例如 `/Users/code/Zi-Snap/build-local/ZiSnap.app`）；改完代码后直接原地覆盖更新，禁止重复堆砌多个版本。

## 3. 测试版放同目录、名字加 `-test`

如果确实需要额外打一个临时测试版来对比或验证，**也不能放到别的目录**，必须就放在主 App 旁边，且文件名加上 `-test`（例如 `/Users/code/Zi-Snap/build-local/ZiSnap-test.app`）。

```text
/Users/code/Zi-Snap/build-local/
├── ZiSnap.app        # 唯一主构建（原地覆盖更新）
└── ZiSnap-test.app   # 仅在需要对比验证时放在旁边的测试版
```

## 4. 当前构建分工（Mac 本地 vs GitHub Actions）

- **本机 Mac**：仅保留开发版调试（输出严格遵守以上第 1–3 条）。
- **GitHub Actions**：默认**只构建并上传 Windows 的 `.exe` 安装版和 `.zip` 便携版**（推送 `v*` 标签或手动填写 `release_tag` 即可自动覆盖对应 Release），默认**不跑 macOS 任务、不消耗 macOS 额度**。
