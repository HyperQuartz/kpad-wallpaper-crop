<div align="center">

# kpad-wallpaper-crop

**REDMI K Pad 2（HyperOS 4 / Android 16）壁纸原生分辨率、横竖屏独立焦点裁切与旋转零跳变模块**

**NyaZygisk / Zygisk 原生注入**（无需 LSPosed），解锁竖屏 `1880×3008` 原生分辨率渲染，通过 OpenGL ES PLT Hook 实现横竖屏独立焦点与缩放，并以 `finishDrawing` 同步屏障消除旋转跳变。

![Version](https://img.shields.io/badge/version-v2.0.0-blue)
![Platform](https://img.shields.io/badge/HyperOS-4%20(Android%2016)-orange)
![Arch](https://img.shields.io/badge/arch-arm64--v8a-green)
![Root](https://img.shields.io/badge/Root-SukiSU%20%2F%20KernelSU%20%2B%20NyaZygisk-lightgrey)

</div>

---

## 📱 目标设备与适配环境

| 项目 | 实测规格 / 版本 |
|---|---|
| **目标机型** | **REDMI K Pad 2**（型号 `26048RP6AC`，代号 `yili`） |
| **屏幕参数** | `3008 × 1880`（横屏）/ `1880 × 3008`（竖屏），`403 ppi` |
| **系统版本** | `HyperOS 4.0.4.0.XAKCNXM.D02` · `Android 16`（SDK 36）· 内核 `6.12.69-android16` |
| **Root 与注入** | `SukiSU v3.0.0 (LKM)` + `NyaZygisk v2.5` |
| **联动模块** | 搭配 [kpad-ipados-grid](https://github.com/MakeHyperLikeIos/kpad-ipados-grid)（`96 µs` 横竖屏布局热切 + 本模块 `12 ms` 壁纸同步屏障，消除旋转割裂感） |

---

## ✨ 核心能力

1. **解锁竖屏原生分辨率渲染**
   - 仅注入 `com.miui.miwallpaper`（其余进程立刻 `DLCLOSE_MODULE_LIBRARY`），将 `WallpaperConfig` 相关静态限制字段清零，使竖屏壁纸 Surface 以原生 **`1880×3008`** 渲染，彻底告别竖屏模糊压缩。
2. **横竖屏独立焦点与缩放（OpenGL ES PLT Hook）**
   - 挂钩 `glViewport` 与 `glUniformMatrix4fv`，根据当前 Surface 宽高自动区分横屏 / 竖屏，分别应用独立的焦点坐标 `(fx, fy)` 与缩放倍率 `zoom`，解决宽屏壁纸竖屏裁切偏心或主体被裁切的问题。
3. **旋转零跳变（Warm Cache + `finishDrawing` 同步屏障）**
   - 保持 `ImageWpCacheManager` 预热缓存命中，并通过 `eglSwapBuffers` 与 `BinderProxy.transactNative` 建立 `finishDrawing` 同步屏障，将屏幕旋转时的壁纸重绘从转场后 `122 ms` 突兀跳变提前至转场前 `12–13 ms` 平滑完成。

---

## 📦 安装使用

前往 [Releases (v2.0.0)](https://github.com/MakeHyperLikeIos/kpad-wallpaper-crop/releases/tag/v2.0.0) 下载 `kpad-wallpaper-crop-v2.0.0.zip` 与 `install.sh`：

- **方式一：电脑端一键刷入**（需连接 `adb` 且已授权 Root）
  ```bash
  bash install.sh
  ```
- **方式二：手机端直接刷入**
  在 SukiSU / KernelSU 管理器中直接安装 `kpad-wallpaper-crop-v2.0.0.zip` 并重启，或命令行执行：
  ```sh
  /data/adb/ksud module install /sdcard/Download/kpad-wallpaper-crop-v2.0.0.zip
  reboot
  ```

---

## ⚙️ 参数配置（`debug.kpad.wp.*` / `persist.kpad.wp.*`）

所有参数优先读取 `debug.kpad.wp.*`（临时调试，立即生效），未设置时回退到 `persist.kpad.wp.*`（重启保留）：

| 属性名 | 默认值 | 说明 |
|---|---|---|
| `en` | `1` | 总开关（`0` 关闭、`1` 开启） |
| `native` | `1` | 原生分辨率渲染开关 |
| `cache` | `1` | 位图热缓存优化开关 |
| `sync_ms` | `80` | `finishDrawing` 同步屏障最大等待时间（`0~200 ms`） |
| `pfx` / `pfy` | `0.50` / `0.50` | 竖屏水平/垂直焦点（`0.0~1.0`） |
| `pzoom` | `1.00` | 竖屏额外缩放倍率（`1.0~3.0`） |
| `lfx` / `lfy` | `0.50` / `0.50` | 横屏水平/垂直焦点（`0.0~1.0`） |
| `lzoom` | `1.00` | 横屏额外缩放倍率（`1.0~3.0`） |
| `log` | `0` | 每帧详细矩阵日志开关（`0` 仅变化时输出） |

示例（设置竖屏水平焦点偏左至 `0.35` 并永久保留）：
```bash
adb shell su -c "setprop persist.kpad.wp.pfx 0.35"
```

日志查看：`adb logcat -s KPAD_WP`

---

## 🧩 MakeHyperLikeIos 全家桶联动生态

本系列共 5 个原生模块专为 **REDMI K Pad 2（HyperOS 4 / Android 16）** 协同设计，互不冲突；可前往组织主页 [MakeHyperLikeIos/.github](https://github.com/MakeHyperLikeIos/.github) 使用 `install-all.sh` 一键联装：

| 模块 | 版本 | 负责范围与联动说明 |
|---|---|---|
| [kpad-ipados-grid](https://github.com/MakeHyperLikeIos/kpad-ipados-grid) | `v2.0.0` | 横屏 `6×5` 居中收拢、竖屏 `5×6`、Dock 高度/间距/同心圆角、抽屉箭头隐藏、标签 `12 dp / w600` |
| [kpad-ios-glass](https://github.com/MakeHyperLikeIos/kpad-ios-glass) | `v2.0.0` | iPadOS 26 Liquid Glass 原生着色器（锁屏/控制中心/通知中心 HWUI + 桌面 Dock/文件夹 HyOS Vulkan） |
| [kpad-ios-fonts](https://github.com/MakeHyperLikeIos/kpad-ios-fonts) | `v2.0.0` | SF Pro Text VF + 苹方 SC 全 7 档字重（为 `grid` 桌面标签与 `statusbar` 时间提供 `Semibold 600` 字体源） |
| [kpad-ios-statusbar](https://github.com/MakeHyperLikeIos/kpad-ios-statusbar) | `v2.0.0` | iOS 圆角胶囊电池 + 115 个同轴 SF Symbols 状态栏图标 + `Semibold 600` 时钟/日期 |
| **[kpad-wallpaper-crop](https://github.com/MakeHyperLikeIos/kpad-wallpaper-crop)** | `v2.0.0` | **（当前仓库）** 竖屏 `1880×3008` 原生分辨率壁纸、横竖屏独立焦点/缩放与 `12 ms` 旋转零跳变 |

---

## 📂 目录结构

```text
src/                 Zygisk 原生注入源码（wallpaper_crop.cpp）
module/              KernelSU / SukiSU 模块配置（module.prop、customize.sh）
tools/               编译打包与一键安装脚本
```

## 🛠️ 从源码构建

需要 Android NDK 与 Python 3：

```bash
bash tools/build.sh      # 编译 arm64-v8a.so 并生成 dist/kpad-wallpaper-crop-v2.0.0.zip
bash tools/install.sh    # 一键刷入并重启
```

## ⚠️ 注意事项

在 SukiSU / Magisk 管理器中卸载模块并重启即可完全恢复原厂壁纸裁切行为。
