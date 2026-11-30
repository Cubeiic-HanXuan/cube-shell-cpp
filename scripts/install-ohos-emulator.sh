#!/usr/bin/env bash
# install-ohos-emulator.sh — 把打包好的 entry-default-unsigned.hap 装到鸿蒙模拟器并启动
#
# 用法：
#   ./scripts/install-ohos-emulator.sh            # 安装 + 启动
#   ./scripts/install-ohos-emulator.sh --no-start # 只安装不启动
#   ./scripts/install-ohos-emulator.sh --restart  # 先 force-stop 再装再启动（改代码重测用）
#
# 前提：
#   1. 已用 ./scripts/build-ohos-app.sh --hap 打出 HAP
#   2. 模拟器已启动且 hdc 已连接（脚本会自动 tconn 一次兜底）
#
# 环境变量覆盖（都有默认值）：
#   HDC        hdc 工具路径（默认 ~/Library/OpenHarmony/Sdk/23/toolchains/hdc）
#   HAP        要安装的 HAP 路径（默认 build-ohos 下 entry-default-unsigned.hap）
#   BUNDLE     应用 bundle 名（默认 org.qtproject.example.cube_shell）
#   ABILITY    应用 ability 名（默认 QAbility）

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$PROJECT_ROOT"

# ---------------------------------------------------------------------------
# 参数
# ---------------------------------------------------------------------------
DO_START=1
DO_RESTART=0
for arg in "$@"; do
    case "$arg" in
        --no-start) DO_START=0 ;;
        --restart)  DO_RESTART=1 ;;
        -h|--help)
            sed -n '2,20p' "$0"; exit 0 ;;
        *) echo "未知参数: $arg（支持 --no-start / --restart / --help）" >&2; exit 1 ;;
    esac
done

# ---------------------------------------------------------------------------
# 路径 / 常量（环境变量可覆盖）
# ---------------------------------------------------------------------------
HDC="${HDC:-$HOME/Library/OpenHarmony/Sdk/23/toolchains/hdc}"
HAP="${HAP:-$PROJECT_ROOT/build-ohos/hap/entry/build/default/outputs/default/entry-default-unsigned.hap}"
BUNDLE="${BUNDLE:-org.qtproject.example.cube_shell}"
ABILITY="${ABILITY:-QAbility}"
# 模拟器默认通过 127.0.0.1:5555 连接（DevEco 模拟器标准端口）
EMULATOR_ADDR="${EMULATOR_ADDR:-127.0.0.1:5555}"

# fail 走英文文案：见 build-ohos-app.sh 头部关于 macOS bash 3.2 多字节展开 bug 的说明。
fail() { echo "ERROR: $*" >&2; exit 1; }

# ---------------------------------------------------------------------------
# 前置检查
# ---------------------------------------------------------------------------
[[ -x "$HDC" ]] || fail "hdc not found: $HDC (set HDC to override)"
[[ -f "$HAP" ]] || fail "HAP not found: $HAP — run ./scripts/build-ohos-app.sh --hap first"

echo "=== 安装到鸿蒙模拟器 ==="
echo "  hdc    : $HDC"
echo "  hap    : $HAP"
echo "  bundle : $BUNDLE / $ABILITY"
echo ""

# ---------------------------------------------------------------------------
# 确认模拟器连接；没有则尝试 tconn 一次
# ---------------------------------------------------------------------------
if ! "$HDC" list targets 2>/dev/null | grep -q .; then
    echo "未发现已连接设备，尝试连接 $EMULATOR_ADDR ..."
    "$HDC" tconn "$EMULATOR_ADDR" >/dev/null 2>&1 || true
    sleep 2
fi
"$HDC" list targets 2>/dev/null | grep -q . \
    || fail "no emulator/device connected — start the DevEco emulator, then: $HDC tconn $EMULATOR_ADDR"

echo "已连接设备："
"$HDC" list targets | sed 's/^/  /'
echo ""

# ---------------------------------------------------------------------------
# 可选：先停掉正在运行的实例（改代码重测时保证用新包）
# ---------------------------------------------------------------------------
if [[ "$DO_RESTART" == 1 ]]; then
    echo "停止正在运行的实例 ..."
    "$HDC" shell aa force-stop "$BUNDLE" >/dev/null 2>&1 || true
fi

# ---------------------------------------------------------------------------
# 安装（-r 覆盖安装）
# ---------------------------------------------------------------------------
echo "安装 HAP ..."
"$HDC" install -r "$HAP"
echo ""

# ---------------------------------------------------------------------------
# 启动
# ---------------------------------------------------------------------------
if [[ "$DO_START" == 1 ]]; then
    echo "启动应用 ..."
    "$HDC" shell aa start -b "$BUNDLE" -a "$ABILITY"
    echo ""
    echo "✅ 完成。停止用：$HDC shell aa force-stop $BUNDLE"
else
    echo "✅ 已安装（--no-start，未启动）。启动用：$HDC shell aa start -b $BUNDLE -a $ABILITY"
fi
