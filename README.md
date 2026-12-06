# kpad-wallpaper-crop

面向 **REDMI K Pad 2（`26048RP6AC` / HyperOS 4 / Android 16）** 的壁纸原生分辨率渲染、横竖屏独立焦点裁切/缩放与旋转零跳变模块（**NyaZygisk / Zygisk 原生注入**，无需 LSPosed）。

---

## 核心能力

1. **解锁竖屏原生分辨率渲染**
   - 注入 `com.miui.miwallpaper`，将 `WallpaperConfig` 相关静态限制字段清零，使竖屏壁纸 Surface 以原生 **`1880×3008`** 渲染（而非被压缩后的低分辨率）。
2. **横竖屏独立焦点与缩放（OpenGL ES PLT Hook）**
   - 挂钩 `glViewport` 与 `glUniformMatrix4fv`，根据当前 Surface 宽高自动区分横屏 / 竖屏，分别应用独立的焦点坐标 `(fx, fy)` 与缩放倍率 `zoom`，解决宽屏壁纸竖屏裁切偏心或主体被切的问题。
3. **旋转零跳变（Warm Cache + `finishDrawing` 同步屏障）**
   - 保持 `ImageWpCacheManager` 预热缓存命中，并通过 `eglSwapBuffers` 与 `BinderProxy.transactNative` 建立 `finishDrawing` 同步屏障，将屏幕旋转时的壁纸重绘从转场后 `122 ms` 突兀跳变提前至转场前 `12–13 ms` 平滑完成。

---

## 参数配置（支持热更新与重启持久化）

所有参数优先读取 `debug.kpad.wp.*`（临时调试，立即生效），未设置时回退到 `persist.kpad.wp.*`（重启保留）：

| 属性名（`persist.kpad.wp.*` / `debug.kpad.wp.*`） | 默认值 | 说明 |
| :--- | :--- | :--- |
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

---

## 构建、安装与验证

```bash
# 1. 编译 arm64-v8a Zygisk .so 并打包 dist/kpad-wallpaper-crop-v1.0.0.zip
bash tools/build.sh

# 2. 通过 ksud/magisk 刷入并重启
bash tools/install.sh

# 3. 查看注入与渲染日志
adb shell logcat -d -s KPAD_WP
```

在 SukiSU / Magisk 管理器中卸载模块并重启即可完全恢复原厂行为。
