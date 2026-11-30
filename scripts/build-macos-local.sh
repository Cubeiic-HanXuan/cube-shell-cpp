#!/usr/bin/env bash
# 本机专用打包：按当前 macOS 主版本构建（本机 26.x -> 26.0），不修改公共 CMake/CI。
# 用法：bash scripts/build-macos-local.sh [--skip-build] [--dmg]
# 默认生成版本化 .app（dist/macos-local/latest/cube-shell.app 指向最近成功的包）。
# --dmg 或 SKIP_DMG=0 额外生成 DMG。
# 可选环境变量：BUILD_DIR、DIST_DIR、LOCAL_MACOS_TARGET、JOBS、QMAKE。
# BUILD_DIR 必须是本脚本创建的目录，不能复用 build/ 或 build-rdp/ 的既有缓存。
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SKIP_BUILD=0
SKIP_DMG="${SKIP_DMG:-1}"
for arg in "$@"; do
    case "$arg" in
        --skip-build) SKIP_BUILD=1 ;;
        --dmg) SKIP_DMG=0 ;;
        -h|--help)
            printf '%s\n' \
                '用法：bash scripts/build-macos-local.sh [--skip-build] [--dmg]' \
                '默认：dist/macos-local/latest/cube-shell.app，部署目标为本机 macOS 主版本。' \
                '编译缓存在 build-macos-local/.compile；每次打包使用全新的临时目录，不覆盖旧应用。' \
                '环境变量：BUILD_DIR、DIST_DIR、LOCAL_MACOS_TARGET、JOBS、QMAKE、SKIP_DMG。' \
                '仅用于本机打包；不会修改公共 CMake、plist 模板或 GitHub Actions 工作流。'
            exit 0 ;;
        *) printf '未知参数：%s\n' "$arg" >&2; exit 2 ;;
    esac
done
[[ "$(uname -s)" == Darwin ]] || { printf '仅支持在 macOS 本机运行。\n' >&2; exit 1; }
[[ "$SKIP_DMG" == 0 || "$SKIP_DMG" == 1 ]] || { printf 'SKIP_DMG 只能是 0 或 1。\n' >&2; exit 2; }
for tool in cmake python3 brew codesign otool nm plutil; do
    command -v "$tool" >/dev/null || { printf '缺少工具：%s\n' "$tool" >&2; exit 1; }
done
if [[ "$SKIP_DMG" == 0 ]]; then
    command -v create-dmg >/dev/null || { printf '生成 DMG 需要 create-dmg。\n' >&2; exit 1; }
fi

cd "$PROJECT_ROOT"
SYSTEM_VERSION="$(sw_vers -productVersion)"
LOCAL_MACOS_TARGET="${LOCAL_MACOS_TARGET:-${SYSTEM_VERSION%%.*}.0}"
ARCH="$(uname -m)"
JOBS="${JOBS:-$(sysctl -n hw.ncpu)}"
QMAKE="${QMAKE:-$(command -v qmake || true)}"
[[ -n "$QMAKE" && -x "$QMAKE" ]] || { printf '找不到 qmake，请通过 QMAKE 指定本机 Qt 的 qmake 路径。\n' >&2; exit 1; }
QT_PREFIX="$("$QMAKE" -query QT_INSTALL_PREFIX)"
QT_LIBS="$("$QMAKE" -query QT_INSTALL_LIBS)"
QT_BINS="$("$QMAKE" -query QT_INSTALL_BINS)"
MACDEPLOYQT="$QT_BINS/macdeployqt"
[[ -x "$MACDEPLOYQT" ]] || { printf '找不到匹配当前 Qt 的 macdeployqt：%s\n' "$MACDEPLOYQT" >&2; exit 1; }
BREW_PREFIX="$(brew --prefix)"
export PATH="$QT_BINS:$PATH"
export MACOSX_DEPLOYMENT_TARGET="$LOCAL_MACOS_TARGET"

python3 -I - "$LOCAL_MACOS_TARGET" "$SYSTEM_VERSION" <<'PY'
import re, sys

def version(text):
    if not re.fullmatch(r"\d+(?:\.\d+){0,2}", text):
        raise SystemExit(f"无效 macOS 版本：{text}")
    parts = tuple(map(int, text.split('.')))
    return parts + (0,) * (3 - len(parts))

if version(sys.argv[1]) > version(sys.argv[2]):
    raise SystemExit("部署目标高于本机系统版本，请检查 LOCAL_MACOS_TARGET。")
PY

BUILD_DIR="$(python3 -I -c 'import pathlib,sys; print(pathlib.Path(sys.argv[1]).expanduser().resolve())' "${BUILD_DIR:-build-macos-local}")"
DIST_DIR="$(python3 -I -c 'import pathlib,sys; print(pathlib.Path(sys.argv[1]).expanduser().resolve())' "${DIST_DIR:-dist/macos-local}")"
MARKER="$BUILD_DIR/.cube-shell-macos-local"
if [[ -d "$BUILD_DIR" && ! -f "$MARKER" && -n "$(find "$BUILD_DIR" -mindepth 1 -maxdepth 1 -print -quit)" ]]; then
    printf '拒绝复用非本脚本创建的目录：%s\n请使用新的独立 BUILD_DIR，避免影响现有构建或 CI 缓存。\n' "$BUILD_DIR" >&2
    exit 1
fi
if [[ -f "$MARKER" && "$(< "$MARKER")" != "$PROJECT_ROOT" ]]; then
    printf '构建目录属于其他源码目录：%s\n请选择新的 BUILD_DIR。\n' "$BUILD_DIR" >&2
    exit 1
fi
if [[ "$SKIP_BUILD" == 1 && ! -f "$MARKER" ]]; then
    printf '没有可复用的本机构建，请先不带 --skip-build 执行一次。\n' >&2
    exit 1
fi
mkdir -p "$BUILD_DIR"
printf '%s\n' "$PROJECT_ROOT" > "$MARKER"
COMPILE_DIR="$BUILD_DIR/.compile"
LOCAL_META="$COMPILE_DIR/.macos-local"
RAW_APP="$COMPILE_DIR/bin/cube-shell.app"
BUNDLER="$PROJECT_ROOT/scripts/macos_bundle_dylibs.py"
LOCAL_PACKAGER="$PROJECT_ROOT/scripts/macos_local_package.py"
[[ -f "$BUNDLER" && -f "$LOCAL_PACKAGER" ]] || { printf '缺少本机打包辅助脚本。\n' >&2; exit 1; }
if [[ "$SKIP_BUILD" == 1 && ! -f "$RAW_APP/Contents/MacOS/cube-shell" ]]; then
    printf '新版尚无干净的编译缓存，请先去掉 --skip-build 执行一次。旧应用不会被修改。\n' >&2
    exit 1
fi

LOCK_DIR="$BUILD_DIR/.local-package-lock"
if ! mkdir "$LOCK_DIR" 2>/dev/null; then
    printf '该工作目录已有打包任务或残留锁：%s\n请先确认其他任务已结束。\n' "$LOCK_DIR" >&2
    exit 1
fi
printf '%s\n' "$$" > "$LOCK_DIR/pid"
STAGE_ROOT=""
PUBLISHED=0
cleanup() {
    status=$?
    if [[ "$status" != 0 && -n "$STAGE_ROOT" ]]; then
        if [[ "$PUBLISHED" == 1 ]]; then
            printf '应用已发布，但后续步骤失败。诊断目录：%s\n' "$STAGE_ROOT" >&2
        else
            printf '打包失败，未更新 latest。诊断目录：%s\n' "$STAGE_ROOT" >&2
        fi
    fi
    rm -f "$LOCK_DIR/pid"
    rmdir "$LOCK_DIR"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
mkdir -p "$LOCAL_META"

printf '===================================================================\n'
printf '本机 macOS 打包（不改变 CI 配置）\n  本机系统：%s\n  部署目标：%s\n  架构：%s\n  构建目录：%s\n' \
    "$SYSTEM_VERSION" "$LOCAL_MACOS_TARGET" "$ARCH" "$BUILD_DIR"

if [[ "$SKIP_BUILD" == 0 ]]; then
    # 仅规范化构建目录里的副本；原模板的注释和 CI 行为保持不变。
    plutil -convert xml1 -o "$LOCAL_META/Info.plist.in" "$PROJECT_ROOT/packaging/Info.plist.in"
    plutil -replace LSMinimumSystemVersion -string "$LOCAL_MACOS_TARGET" "$LOCAL_META/Info.plist.in"
    if ! /usr/libexec/PlistBuddy -c 'Print NSMicrophoneUsageDescription' "$LOCAL_META/Info.plist.in" >/dev/null 2>&1; then
        /usr/libexec/PlistBuddy -c 'Add NSMicrophoneUsageDescription string 用于您主动开启的语音输入，将麦克风录音转换为文字。' "$LOCAL_META/Info.plist.in"
    fi

    # 本地配置钩子仅由本脚本的 -D 参数启用，不改 src/app/CMakeLists.txt。
    # 公共项目可能在 Qt 自动 finalization 之后才指定 plist，因此在此显式注册插件。
    cat > "$LOCAL_META/microphone_plugin.cpp" <<'CPP'
#include <QtPlugin>
Q_IMPORT_PLUGIN(QDarwinMicrophonePermissionPlugin)
CPP
    cat > "$LOCAL_META/configure.cmake" <<'CMAKE'
function(cubeshell_finalize_macos_local)
    set_target_properties(cube-shell PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_BINARY_DIR}/.macos-local/Info.plist.in")
    if(CUBESHELL_WITH_VOICE)
        if(NOT TARGET Qt6::QDarwinMicrophonePermissionPlugin)
            message(FATAL_ERROR "Local macOS voice build requires Qt's Darwin microphone permission plugin")
        endif()
        get_target_property(already_imported cube-shell
            _qt_has_QDarwinMicrophonePermissionPlugin_usage_description)
        if(NOT already_imported)
            target_sources(cube-shell PRIVATE "${CMAKE_BINARY_DIR}/.macos-local/microphone_plugin.cpp")
            target_link_libraries(cube-shell PRIVATE Qt6::QDarwinMicrophonePermissionPlugin)
            get_target_property(separate_request Qt6::QDarwinMicrophonePermissionPlugin
                _qt_darwin_permissison_separate_request)
            if(separate_request)
                target_link_options(cube-shell PRIVATE "LINKER:-u,_QDarwinMicrophonePermissionRequest")
            endif()
        endif()
    endif()
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL cubeshell_finalize_macos_local)
CMAKE

    printf '\n==> [1/5] 配置并编译完整功能版本\n'
    cmake -S "$PROJECT_ROOT" -B "$COMPILE_DIR" \
        -U LIBSSH2_INCLUDE_DIR -U LIBSSH2_LIBRARY \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE:FILEPATH= \
        -DCUBESHELL_PLATFORM_OHOS=OFF \
        -DCMAKE_OSX_ARCHITECTURES="$ARCH" \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="$LOCAL_MACOS_TARGET" \
        -DCMAKE_PREFIX_PATH="$QT_PREFIX;$BREW_PREFIX" \
        -DQt6_DIR="$QT_PREFIX/lib/cmake/Qt6" \
        "-DCMAKE_PROJECT_cube-shell_INCLUDE:FILEPATH=$LOCAL_META/configure.cmake" \
        -DCUBESHELL_WITH_SSH=ON -DCUBESHELL_WITH_RDP=ON \
        -DCUBESHELL_WITH_SERIAL=ON -DCUBESHELL_WITH_LOCALPTY=ON \
        -DCUBESHELL_WITH_VOICE=ON -DCUBESHELL_WITH_LOCALPROC=ON
    cmake --build "$COMPILE_DIR" --target cube-shell --parallel "$JOBS"
else
    printf '\n==> [1/5] 跳过编译，复用本机构建\n'
fi
[[ -f "$RAW_APP/Contents/MacOS/cube-shell" ]] || { printf '找不到干净编译产物：%s\n' "$RAW_APP" >&2; exit 1; }
ACTUAL_TARGET="$(/usr/libexec/PlistBuddy -c 'Print LSMinimumSystemVersion' "$RAW_APP/Contents/Info.plist")"
[[ "$ACTUAL_TARGET" == "$LOCAL_MACOS_TARGET" ]] || { printf '已有编译产物目标为 %s，请去掉 --skip-build 重新编译。\n' "$ACTUAL_TARGET" >&2; exit 1; }

printf '\n==> [2/5] 在全新临时包中部署运行时\n'
mkdir -p "$DIST_DIR/.staging"
STAGE_ROOT="$(mktemp -d "$DIST_DIR/.staging/package-XXXXXX")"
APP="$STAGE_ROOT/bin/cube-shell.app"
DEPLOY_LOG="$STAGE_ROOT/macdeployqt.log"
python3 -I "$LOCAL_PACKAGER" prepare "$RAW_APP" "$APP"
# 只给本次部署提供 Qt 查找桥接，绝不将包外 Qt 路径带入最终应用。
ln -s "$QT_LIBS" "$STAGE_ROOT/bin/lib"
if ! "$MACDEPLOYQT" "$APP" -always-overwrite "-libpath=$QT_LIBS" 2>&1 | tee "$DEPLOY_LOG"; then
    printf 'macdeployqt 执行失败，停止签名/发布。日志：%s\n' "$DEPLOY_LOG" >&2
    exit 1
fi
if grep -Eq '(^|[[:space:]])ERROR:' "$DEPLOY_LOG"; then
    printf 'macdeployqt 报告部署错误，即使退出码为 0 也不能继续。日志：%s\n' "$DEPLOY_LOG" >&2
    exit 1
fi
rm "$STAGE_ROOT/bin/lib"
rm -f "$APP/Contents/PlugIns/platforminputcontexts/libqtvirtualkeyboardplugin.dylib" \
      "$APP/Contents/PlugIns/imageformats/libqpdf.dylib"
python3 -I "$LOCAL_PACKAGER" normalize "$APP" --bundler "$BUNDLER"

printf '\n==> [3/5] 严格校验、签名并发布全新版本\n'
python3 -I "$LOCAL_PACKAGER" finish "$APP" --arch "$ARCH" --target "$LOCAL_MACOS_TARGET" \
    --output "$DIST_DIR" --result "$STAGE_ROOT/result.json" --log "$DEPLOY_LOG"
PUBLISHED=1
APP="$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["app"])' "$STAGE_ROOT/result.json")"

printf '\n==> [4/5] 核验已发布应用\n'
codesign --verify --deep --strict "$APP"
plutil -lint "$APP/Contents/Info.plist"
if [[ "$SKIP_DMG" == 0 ]]; then
    printf '\n==> [5/5] 生成本机版 DMG\n'
    VERSION="$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$APP/Contents/Info.plist")"
    DMG="${APP%/*}/CubeShell-$VERSION-$ARCH-local-macos$LOCAL_MACOS_TARGET.dmg"
    create-dmg --volname CubeShell --window-pos 200 120 --window-size 640 400 \
        --icon-size 100 --icon cube-shell.app 160 185 --app-drop-link 480 185 \
        --hide-extension cube-shell.app "$DMG" "$APP"
    printf 'DMG：%s\n' "$DMG"
else
    printf '\n==> [5/5] 仅生成 .app，不生成 DMG\n'
fi
printf '\n完成：%s\n最近成功的应用：%s/latest/cube-shell.app\n部署目标：macOS %s（%s），不是兼容旧系统的 CI 发布包。\n' \
    "$APP" "$DIST_DIR" "$LOCAL_MACOS_TARGET" "$ARCH"
