#!/usr/bin/env bash
# build-ohos-app.sh — 鸿蒙PC cube-shell 交叉编译 + 可选 HAP 打包
#
# 分两阶段：
#   阶段 A（本脚本核心）：用 Qt for HarmonyOS 6.12.0 交叉编译 cube-shell，
#         产出 build-ohos/src/app/libcube-shell.so（aarch64-linux-ohos）。
#   阶段 B（可选，--hap）：用 harmonydeployqt + hvigorw 把 .so 打进 HAP。
#         需要 DevEco Studio（hvigorw）与签名材料，见 docs/鸿蒙PC适配方案.md 阶段 4。
#
# 用法：
#   ./scripts/build-ohos-app.sh              # 只编译 .so
#   ./scripts/build-ohos-app.sh --hap        # 编译 + 打 HAP（未签名）
#   ./scripts/build-ohos-app.sh --clean      # 先删 build-ohos 再编译
#
# 前置条件：
#   1. Qt for HarmonyOS 6.12.0（默认 ~/Qt/6.12.0/harmonyos_arm64_v8a，可 QT_OHOS 覆盖）
#      及配套主机端（默认 ~/Qt/6.12.0/macos，可 QT_HOST 覆盖）
#   2. OpenHarmony NDK（默认 ~/Library/OpenHarmony/Sdk/26.0.0/native，可 OHOS_NDK 覆盖）
#   3. C 依赖已交叉编译：./scripts/build-ohos-deps.sh（产物在 third_party/ohos/aarch64）
#
# 环境变量覆盖（都有默认值，通常无需设置）：
#   QT_OHOS   Qt for HarmonyOS kit 根目录
#   QT_HOST   Qt 主机端（moc/rcc 所在）根目录
#   OHOS_NDK  OpenHarmony native SDK 目录
#   HVIGORW   hvigorw 路径（仅 --hap 需要；默认取 DevEco Studio 自带）

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$PROJECT_ROOT"

# ---------------------------------------------------------------------------
# 参数
# ---------------------------------------------------------------------------
DO_HAP=0
DO_CLEAN=0
for arg in "$@"; do
    case "$arg" in
        --hap)   DO_HAP=1 ;;
        --clean) DO_CLEAN=1 ;;
        -h|--help)
            sed -n '2,30p' "$0"; exit 0 ;;
        *) echo "未知参数: $arg（支持 --hap / --clean / --help）" >&2; exit 1 ;;
    esac
done

# ---------------------------------------------------------------------------
# 路径（环境变量可覆盖）
# ---------------------------------------------------------------------------
QT_OHOS="${QT_OHOS:-$HOME/Qt/6.12.0/harmonyos_arm64_v8a}"
QT_HOST="${QT_HOST:-$HOME/Qt/6.12.0/macos}"
# 单独下载的 ~/Library/OpenHarmony/Sdk/26.0.0 是空壳，真正的 NDK 在 DevEco 自带 SDK 里。
OHOS_NDK="${OHOS_NDK:-/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/native}"
DEPS="$PROJECT_ROOT/third_party/ohos/aarch64"
OHOS_TC="$OHOS_NDK/build/cmake/ohos.toolchain.cmake"
HVIGORW="${HVIGORW:-/Applications/DevEco-Studio.app/Contents/tools/hvigor/bin/hvigorw}"
# hvigorw 需要 DEVECO_SDK_HOME 指向一份「完整 HarmonyOS SDK」——即按
#   <root>/<stage>/{openharmony,hms}/<component>  布局、且各组件带 sdk-pkg.json 的 SDK。
# 关键结论（踩坑后验证）：
#   * DevEco Studio 自带的 /Applications/DevEco-Studio.app/Contents/sdk 就是这样一份
#     完整 SDK（API 26，含 toolchains/lib/libimage_transcoder_shared.dylib 等资源编译
#     依赖），直接用它能打通 hvigor 的组件扫描 + 资源编译。
#   * 单独下载的 API 23 SDK（~/Library/OpenHarmony/Sdk/23）只含 oh-uni-package.json、
#     缺 sdk-pkg.json 与 default/openharmony 布局，hvigor 扫不到 → 报 00303168
#     "SDK component missing"。因此**不要**把 DEVECO_SDK_HOME 指向它。
DEVECO_SDK_HOME="${DEVECO_SDK_HOME:-/Applications/DevEco-Studio.app/Contents/sdk}"

# fail 走英文文案：macOS 自带 bash 3.2 在 UTF-8 locale 下对含多字节字符的
# 双引号字符串做参数展开时有已知 bug（报 "...OHOS_TC�: unbound variable"），
# 用英文可彻底绕开，不影响中文 echo 的正常输出。
fail() { echo "ERROR: $*" >&2; exit 1; }

# ---------------------------------------------------------------------------
# 前置检查
# ---------------------------------------------------------------------------
[[ -x "$QT_OHOS/bin/qt-cmake" ]]   || fail "Qt for HarmonyOS not found: $QT_OHOS (set QT_OHOS to override)"
[[ -d "$QT_HOST/lib/cmake" ]]      || fail "Qt host kit not found: $QT_HOST (set QT_HOST to override)"
[[ -f "$OHOS_TC" ]]                || fail "OHOS NDK toolchain not found: $OHOS_TC (set OHOS_NDK to override)"
[[ -f "$DEPS/lib/libssh2.a" ]]     || fail "C deps not cross-compiled: missing $DEPS/lib/libssh2.a; run scripts/build-ohos-deps.sh first"

echo "=== 鸿蒙PC cube-shell 交叉编译 ==="
echo "  Qt (OHOS) : $QT_OHOS"
echo "  Qt (host) : $QT_HOST"
echo "  OHOS NDK  : $OHOS_NDK"
echo "  C deps    : $DEPS"
echo ""

[[ "$DO_CLEAN" == 1 ]] && {
    echo "清理 build-ohos/"
    rm -rf build-ohos
    # hvigor 会缓存 build-ohos/hap 的旧路径; --clean 删掉后若不连同 hvigor 缓存清掉,
    # harmonydeployqt 内部调 hvigorw 时会报 "ENOENT: no such file or directory, uv_cwd"。
    if [[ "$DO_HAP" == 1 && -x "$HVIGORW" ]]; then
        "$HVIGORW" --stop-daemon >/dev/null 2>&1 || true
        rm -rf "$HOME/.hvigor" 2>/dev/null || true
    fi
}

# ---------------------------------------------------------------------------
# 阶段 A：交叉编译
# ---------------------------------------------------------------------------
# 关键点（与手工验证过的命令一致）：
#   * 用 Qt for HarmonyOS 自带的 qt-cmake（内部 chainload 它的 qt.toolchain.cmake）
#   * QT_CHAINLOAD_TOOLCHAIN_FILE 指到 NDK 的 ohos.toolchain.cmake——Qt toolchain
#     里硬编码的是 Linux 路径 /opt/harmonyos/...，macOS 下必须显式覆盖
#   * QT_HOST_PATH 提供 moc/rcc 等主机工具
#   * libssh2/OpenSSL 指向预交叉编译的静态库（PIC + OpenSSL 后端，见 build-ohos-deps.sh）
"$QT_OHOS/bin/qt-cmake" -B build-ohos -DCMAKE_BUILD_TYPE=Release \
    -DCUBESHELL_PLATFORM_OHOS=ON \
    -DQT_HOST_PATH="$QT_HOST" \
    -DQT_CHAINLOAD_TOOLCHAIN_FILE="$OHOS_TC" \
    -DCMAKE_PREFIX_PATH="$DEPS" \
    -DOPENSSL_ROOT_DIR="$DEPS" \
    -DOPENSSL_INCLUDE_DIR="$DEPS/include" \
    -DOPENSSL_CRYPTO_LIBRARY="$DEPS/lib/libcrypto.a" \
    -DOPENSSL_SSL_LIBRARY="$DEPS/lib/libssl.a" \
    -DLIBSSH2_INCLUDE_DIR="$DEPS/include" \
    -DLIBSSH2_LIBRARY="$DEPS/lib/libssh2.a"

cmake --build build-ohos -j "$(sysctl -n hw.ncpu 2>/dev/null || echo 8)"

SO="$PROJECT_ROOT/build-ohos/src/app/libcube-shell.so"
[[ -f "$SO" ]] || fail "build finished but artifact not found: $SO"

echo ""
echo "✅ 编译完成：$SO"
file "$SO" | sed 's/^/   /'

# ---------------------------------------------------------------------------
# 阶段 B：打 HAP（可选）
# ---------------------------------------------------------------------------
if [[ "$DO_HAP" == 1 ]]; then
    [[ -x "$HVIGORW" ]] || fail "--hap needs hvigorw, not found: $HVIGORW (set HVIGORW to override)"
    DEPLOY_JSON="$PROJECT_ROOT/build-ohos/src/app/cube-shell-harmony-deployment-settings.json"
    [[ -f "$DEPLOY_JSON" ]] || fail "missing deployment settings $DEPLOY_JSON"

    echo ""
    echo "=== 打包 HAP（harmonydeployqt + hvigorw）==="
    # 未提供签名材料时产出**未签名** HAP，仅供 hdc 安装到开发者设备/模拟器。
    # 上架需签名：见 docs/鸿蒙PC适配方案.md 阶段 4，传 --signing-* 或对应 QT_HARMONYOS_* 环境变量。
    # DEVECO_SDK_HOME 必须指向完整 HarmonyOS SDK（默认取 DevEco 自带，见上方注释）。
    [[ -d "$DEVECO_SDK_HOME/default/openharmony" ]] \
        || fail "DEVECO_SDK_HOME layout wrong: $DEVECO_SDK_HOME (must contain default/openharmony; see header comment)"
    DEVECO_SDK_HOME="$DEVECO_SDK_HOME" \
    "$QT_HOST/bin/harmonydeployqt" \
        --input "$DEPLOY_JSON" \
        --output "$PROJECT_ROOT/build-ohos/hap" \
        --hvigor "$HVIGORW" \
        --release \
        --verbose

    echo ""
    echo "✅ HAP 输出目录：$PROJECT_ROOT/build-ohos/hap"

    # ------------------------------------------------------------------
    # 注入 Qt 运行期缺失的第三方库（libfontconfig/libfreetype/libpng16/
    # libbrotli*/libicu*）。缺它们 libqohos.so 会 dlopen 失败、应用启动即崩。
    # 由 scripts/build-ohos-qt-deps.sh 交叉编译并拷入 libs/arm64-v8a/(已装则跳过),
    # 然后重打一次 HAP 把这些库包进去。
    # ------------------------------------------------------------------
    echo ""
    echo "=== 注入 Qt 第三方依赖库（fontconfig/freetype/png/brotli/ICU）==="
    QT_DEPS_PREFIX="$PROJECT_ROOT/third_party/ohos-qt-deps/aarch64" \
    HAP_LIBS_DIR="$PROJECT_ROOT/build-ohos/hap/entry/libs/arm64-v8a" \
        "$PROJECT_ROOT/scripts/build-ohos-qt-deps.sh" --install-hap

    # ------------------------------------------------------------------
    # 注入 Qt SVG 支持（libQt6Svg + qsvg 图片插件 + qsvgicon 图标引擎）。
    # qdarktheme 全局 QSS 的复选框/单选框指示器、下拉框箭头、树分支箭头等全部
    # 是 SVG（:/qdarktheme/svg/*.svg），而 harmonydeployqt 只部署了 gif/ico/jpeg
    # 三个图片插件。品牌 Logo 已直接链接 Qt6Svg；QSS 仍需要图片插件，否则 SVG 加载
    # 失败——复选框看不见但仍可点击，正是「复选框隐形」症状的根因。
    # 与上面第三方库同窗口注入（harmonydeployqt 之后、重打 HAP 之前），
    # 目录布局与 harmonydeployqt 自身部署插件的布局一致（libs/<abi>/<类别>/）。
    # ------------------------------------------------------------------
    echo ""
    echo "=== 注入 Qt SVG 插件（libQt6Svg + libqsvg + libqsvgicon）==="
    HAP_LIBS="$PROJECT_ROOT/build-ohos/hap/entry/libs/arm64-v8a"
    [[ -f "$QT_OHOS/lib/libQt6Svg.so" ]]                    || fail "missing $QT_OHOS/lib/libQt6Svg.so"
    [[ -f "$QT_OHOS/plugins/imageformats/libqsvg.so" ]]   || fail "missing $QT_OHOS/plugins/imageformats/libqsvg.so"
    [[ -f "$QT_OHOS/plugins/iconengines/libqsvgicon.so" ]] || fail "missing $QT_OHOS/plugins/iconengines/libqsvgicon.so"
    mkdir -p "$HAP_LIBS/imageformats" "$HAP_LIBS/iconengines"
    cp "$QT_OHOS/lib/libQt6Svg.so"                     "$HAP_LIBS/"
    cp "$QT_OHOS/plugins/imageformats/libqsvg.so"    "$HAP_LIBS/imageformats/"
    cp "$QT_OHOS/plugins/iconengines/libqsvgicon.so" "$HAP_LIBS/iconengines/"
    echo "   + libQt6Svg.so / imageformats/libqsvg.so / iconengines/libqsvgicon.so"

    # ------------------------------------------------------------------
    # 注入应用图标。harmonydeployqt 生成的默认图标是「蓝底 + 近乎空白的白色前景」
    # 占位图（AppScope app_icon.png 只有 41x41、foreground 几乎全白），装上后桌面
    # 看不到应用图标。harmonydeployqt 没有 --icon 选项，只能在生成后覆盖媒体资源。
    # 源图用仓库里 1024x1024 的 resources/icons/logo.png（单图源，sips 现缩放），
    # 覆盖启动图标两处引用：
    #   AppScope/app.json5        → $media:app_icon      （应用图标，1024）
    #   entry module.json5        → $media:layered_image （分层前景/背景 288 + startIcon 144）
    # 必须发生在 harmonydeployqt 之后（它会重建 hap 工程）、下方重打 HAP 之前。
    # ------------------------------------------------------------------
    echo ""
    echo "=== 注入应用图标（resources/icons/logo.png）==="
    LOGO_PNG="$PROJECT_ROOT/resources/icons/logo.png"
    HAP_DIR="$PROJECT_ROOT/build-ohos/hap"
    [[ -f "$LOGO_PNG" ]] || fail "missing app icon source: $LOGO_PNG"
    command -v sips >/dev/null 2>&1 || fail "sips not found (needed to resize app icon)"
    sips -z 1024 1024 "$LOGO_PNG" --out "$HAP_DIR/AppScope/resources/base/media/app_icon.png"   >/dev/null
    sips -z 288  288  "$LOGO_PNG" --out "$HAP_DIR/entry/src/main/resources/base/media/foreground.png" >/dev/null
    sips -z 288  288  "$LOGO_PNG" --out "$HAP_DIR/entry/src/main/resources/base/media/background.png" >/dev/null
    sips -z 144  144  "$LOGO_PNG" --out "$HAP_DIR/entry/src/main/resources/base/media/startIcon.png"  >/dev/null
    echo "   + app_icon.png(1024) / foreground.png+background.png(288) / startIcon.png(144)"

    echo ""
    echo "=== 重打 HAP（包含第三方库）==="
    ( cd "$PROJECT_ROOT/build-ohos/hap" && \
      DEVECO_SDK_HOME="$DEVECO_SDK_HOME" \
      "$HVIGORW" assembleHap --mode module -p product=default -p buildMode=release --no-daemon )

    find "$PROJECT_ROOT/build-ohos/hap" -name "*.hap" 2>/dev/null | sed 's/^/   /' || true
fi

echo ""
echo "产物："
echo "  .so : $SO"
[[ "$DO_HAP" == 1 ]] && echo "  HAP : $(find "$PROJECT_ROOT/build-ohos/hap" -name '*-unsigned.hap' 2>/dev/null | head -1)（未签名，hdc 安装到开发者设备/模拟器用；上架需签名）"
echo "签名/上架见 docs/鸿蒙PC适配方案.md 阶段 4。"
