#!/usr/bin/env bash
# build-macos-app.sh — 本机一键产出完全自包含的 cube-shell.app 并打成 DMG。
#
# 流程：Release 构建 → macdeployqt（打 Qt 框架/插件）→ 收编非 Qt 的 Homebrew
# dylib（scripts/macos_bundle_dylibs.py）→ 整包 ad-hoc 重签 → 校验无 brew 残留
# → create-dmg 出 DMG。产物拷到无 Homebrew 的干净 arm64 Mac 也能跑。
#
# 用法：
#   bash scripts/build-macos-app.sh [--skip-build]
# 环境变量（可选）：
#   BUILD_DIR   构建目录（默认 build）
#   DIST_DIR    DMG 输出目录（默认 dist）
#   SKIP_DMG=1  只打 .app，不出 DMG
#
# 注意：本机无代码签名身份，产物为 ad-hoc 签名。分发到其他 Mac 首次打开会被
# Gatekeeper 拦截，需执行一次：
#   xattr -dr com.apple.quarantine /Applications/cube-shell.app
# 或右键 → 打开。要免此步骤需用 Apple Developer ID 重新签名 + 公证（见文末）。

set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$PROJECT_ROOT"

BUILD_DIR="${BUILD_DIR:-build}"
DIST_DIR="${DIST_DIR:-dist}"
APP="$BUILD_DIR/bin/cube-shell.app"
SKIP_BUILD=0
[[ "${1:-}" == "--skip-build" ]] && SKIP_BUILD=1

# 从 CMakeLists 的 project(... VERSION x.y.z) 取版本号，用于 DMG 命名。
VERSION="$(sed -nE 's/^[[:space:]]*VERSION[[:space:]]+([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' \
           < <(grep -A2 '^project(' CMakeLists.txt) | head -1)"
VERSION="${VERSION:-0.0.0}"
ARCH="$(uname -m)"
DMG_NAME="CubeShell-${VERSION}-${ARCH}.dmg"

echo "==================================================================="
echo " cube-shell macOS 打包"
echo "   版本   : $VERSION"
echo "   架构   : $ARCH"
echo "   构建目录: $BUILD_DIR"
echo "   输出   : $DIST_DIR/$DMG_NAME"
echo "==================================================================="

# --- 1) 配置 + Release 构建（POST_BUILD 自带资源拷贝 + ad-hoc 重签）---------
if [[ "$SKIP_BUILD" == 0 ]]; then
    echo "==> [1/6] 配置 + 构建 (Release)"
    cmake -S . -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release
    cmake --build "$BUILD_DIR" --target cube-shell -j"$(sysctl -n hw.ncpu)"
else
    echo "==> [1/6] 跳过构建（--skip-build）"
fi
[[ -d "$APP" ]] || { echo "错误：找不到 $APP" >&2; exit 1; }

# --- 2) macdeployqt：拷 Qt 框架/插件进 bundle ------------------------------
echo "==> [2/6] macdeployqt 部署 Qt 运行时"
macdeployqt "$APP" -always-overwrite

# 剔除桌面终端用不到、且会拖入大型依赖栈的 Qt 插件：
#   * platforminputcontexts/libqtvirtualkeyboardplugin —— 触屏虚拟键盘，拖入整个
#     Qml/Quick 框架栈（几十 MB）；
#   * imageformats/libqpdf —— 把 PDF 当图片读，拖入 QtPdf。
# 删除须在收编器运行之前，这样收编器不会把上述框架补打进来。
PRUNE=(
    "$APP/Contents/PlugIns/platforminputcontexts/libqtvirtualkeyboardplugin.dylib"
    "$APP/Contents/PlugIns/imageformats/libqpdf.dylib"
)
for p in "${PRUNE[@]}"; do
    [[ -e "$p" ]] && { rm -f "$p"; echo "   剔除插件 $(basename "$p")"; }
done

# --- 3) 收编非 Qt 的 Homebrew dylib + 补缺失 Qt 框架 + 规整 rpath ------------
echo "==> [3/6] 收编依赖、补齐 Qt 框架、规整 rpath"
python3 scripts/macos_bundle_dylibs.py "$APP"

# --- 4) 整包重签（macdeployqt 与 install_name_tool 已破坏既有签名）-----------
# 关键：必须保证主可执行文件的代码签名**绑定了 Info.plist**（codesign -dv 显示
# "Info.plist entries=N"）。macOS 的 securityd 靠它确立签名身份；若为
# "Info.plist=not bound"，钥匙串 SecItemAdd/Update 会返回 errSecInvalidInfoPlist
# （-25267，「Info.plist无效（plist或签名已被修改）」），设备密码无法迁入系统钥匙串。
# 已实测：Info.plist 绑定后 SecItemAdd 返回 errSecSuccess（ad-hoc 签名即足够）。
#
# 签名方式：不用 codesign --deep（在嵌套签名被 install_name_tool 破坏的状态下，
# --deep 对顶层 Info.plist 的绑定不可靠，已实测偶发 "not bound"）。改用 Apple 推荐的
# inside-out：先逐个签嵌套 Mach-O（dylib / framework / 插件），最后签顶层 .app，
# 顶层绑定即稳定。结尾硬性闸门校验，绝不静默放出钥匙串坏包。
echo "==> [4/6] 整包 ad-hoc 重签（inside-out）"
# 先签所有嵌套 Mach-O（幂等；逐文件，避开 --deep 的不确定性）。
while IFS= read -r f; do
    codesign --force --sign - "$f" >/dev/null 2>&1
done < <(find "$APP/Contents/Frameworks" "$APP/Contents/PlugIns" \
         \( -name '*.dylib' -o -perm +111 \) -type f ! -type l 2>/dev/null)
# 再签各 .framework 作为整体 bundle。
for fw in "$APP/Contents/Frameworks/"*.framework; do
    [[ -d "$fw" ]] && codesign --force --sign - "$fw" >/dev/null 2>&1
done
# 最后签顶层 .app（绑定 Info.plist 的关键一步）。
codesign --force --sign - "$APP"

info_plist_bound() {
    codesign -dv "$APP" 2>&1 | grep -q "Info.plist entries="
}
# codesign 写完签名后立刻 codesign -dv 偶发读到未刷新的旧签名（not bound），
# 属读写瞬态而非真没绑上。重试几次再判定，避免高负载下误中止。
BOUND=0
for _ in 1 2 3 4 5 6; do
    if info_plist_bound; then BOUND=1; break; fi
    sleep 0.5
done
if [[ "$BOUND" != 1 ]]; then
    echo "错误：签名后 Info.plist 仍未绑定，钥匙串将不可用，终止打包" >&2
    codesign -dv "$APP" 2>&1 | grep -i "Info.plist" >&2
    exit 1
fi
echo "   Info.plist 已绑定进签名（钥匙串可用）"

# --- 5) 校验 ---------------------------------------------------------------
echo "==> [5/6] 校验签名与自包含性"
codesign --verify --deep --strict "$APP"
# 全 bundle 不应再引用本机 Homebrew 绝对路径。
LEFTOVER=0
while IFS= read -r f; do
    if otool -L "$f" 2>/dev/null | grep -qE '/opt/homebrew/|/usr/local/'; then
        echo "  残留 brew 引用：$f" >&2
        otool -L "$f" | grep -E '/opt/homebrew/|/usr/local/' >&2 || true
        LEFTOVER=1
    fi
done < <(find "$APP/Contents" \( -name '*.dylib' -o -perm +111 \) -type f ! -type l)
[[ "$LEFTOVER" == 0 ]] || { echo "错误：仍有 Homebrew 绝对路径残留，未自包含" >&2; exit 1; }
echo "   签名通过、无 Homebrew 残留引用"

# --- 6) 打 DMG --------------------------------------------------------------
if [[ "${SKIP_DMG:-0}" == 1 ]]; then
    echo "==> [6/6] 跳过 DMG（SKIP_DMG=1）"
else
    echo "==> [6/6] 生成 DMG"
    mkdir -p "$DIST_DIR"
    rm -f "$DIST_DIR/$DMG_NAME"
    create-dmg \
        --volname "CubeShell" \
        --window-pos 200 120 \
        --window-size 640 400 \
        --icon-size 100 \
        --icon "cube-shell.app" 160 185 \
        --app-drop-link 480 185 \
        --hide-extension "cube-shell.app" \
        "$DIST_DIR/$DMG_NAME" \
        "$APP"
fi

echo "==================================================================="
echo " 完成"
echo "   自包含 .app : $APP"
[[ "${SKIP_DMG:-0}" == 1 ]] || echo "   DMG         : $DIST_DIR/$DMG_NAME"
echo ""
echo " 分发提示（ad-hoc 签名）：在别的 Mac 首次打开若被 Gatekeeper 拦截，执行"
echo "   xattr -dr com.apple.quarantine /Applications/cube-shell.app"
echo " 或右键 → 打开。要免此步骤，需用 Apple Developer ID 签名并公证："
echo "   codesign --force --deep --options runtime --sign \"Developer ID Application: <Team>\" $APP"
echo "   xcrun notarytool submit <dmg> --apple-id ... --team-id ... --wait"
echo "==================================================================="
