#!/usr/bin/env bash
# build-ohos-deps.sh — 鸿蒙PC 依赖库交叉编译脚本
#
# 用途：将 cube-shell 的 C 依赖（zlib / OpenSSL / libssh2 / yaml-cpp）
#      用 OpenHarmony NDK 交叉编译到 aarch64-linux-ohos，产出静态库 .a。
#
# 用法：
#   export OHOS_SDK_HOME=~/Library/Huawei/Sdk  # 或传给脚本
#   ./scripts/build-ohos-deps.sh
#
# 产物：third_party/ohos/aarch64/{include,lib}/*.{h,a}
#      （zlib.a, libssl.a, libcrypto.a, libssh2.a, libyaml-cpp.a）
#
# 前置条件：DevEco Studio 已下载 Native SDK（NDK）。见 docs/鸿蒙PC适配方案.md 阶段 1。

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# ---------------------------------------------------------------------------
# 1. 探测 OHOS SDK 与 NDK
# ---------------------------------------------------------------------------
if [[ -z "${OHOS_SDK_HOME:-}" ]]; then
    # DevEco Studio / 开源版 SDK 的常见落盘位置（macOS 优先）。
    for _cand in \
        "$HOME/Library/OpenHarmony/Sdk" \
        "$HOME/Library/Huawei/Sdk" \
        "$HOME/OpenHarmony/Sdk" \
        "$HOME/Huawei/Sdk" \
        "${LOCALAPPDATA:-}/OpenHarmony/Sdk" \
        "${LOCALAPPDATA:-}/Huawei/Sdk"
    do
        if [[ -n "$_cand" && -d "$_cand" ]]; then
            OHOS_SDK_HOME="$_cand"
            break
        fi
    done
    if [[ -z "${OHOS_SDK_HOME:-}" ]]; then
        echo "❌ 未找到 OHOS SDK，请设置 OHOS_SDK_HOME 环境变量。" >&2
        echo "   示例: export OHOS_SDK_HOME=~/Library/OpenHarmony/Sdk" >&2
        exit 1
    fi
fi

if [[ ! -d "$OHOS_SDK_HOME" ]]; then
    echo "❌ OHOS_SDK_HOME 指向的目录不存在: $OHOS_SDK_HOME" >&2
    exit 1
fi

# 探测 native/ 目录。两种布局：
#   布局一：<sdk>/native/            —— 已展开的 SDK
#   布局二：<sdk>/<version>/native/  —— DevEco 按版本分目录（如 26.0.0，更常见）
OHOS_NDK=""
if [[ -d "$OHOS_SDK_HOME/native/llvm" ]]; then
    OHOS_NDK="$OHOS_SDK_HOME/native"
else
    # 多版本并存时取最高版本（sort -V 做版本号自然序）。
    while IFS= read -r _cand; do
        [[ -d "$_cand/llvm" ]] && OHOS_NDK="$_cand" && break
    done < <(find "$OHOS_SDK_HOME" -maxdepth 2 -type d -name native 2>/dev/null \
             | sort -Vr)
fi

if [[ -z "$OHOS_NDK" || ! -d "$OHOS_NDK/llvm" ]]; then
    echo "❌ 在 $OHOS_SDK_HOME 下未找到 Native SDK（NDK）。" >&2
    echo "   期望存在：<sdk>/native/llvm 或 <sdk>/<version>/native/llvm" >&2
    echo "   若 SDK 装在别处，请显式指定：export OHOS_SDK_HOME=<路径>" >&2
    echo "   若确实缺少 Native 组件，请在 DevEco → Settings → SDK 勾选后下载。" >&2
    exit 1
fi

OHOS_LLVM="$OHOS_NDK/llvm"
OHOS_SYSROOT="$OHOS_NDK/sysroot"

if [[ ! -d "$OHOS_SYSROOT" ]]; then
    echo "❌ sysroot 不存在: $OHOS_SYSROOT" >&2
    exit 1
fi

# ---------------------------------------------------------------------------
# 2. 编译器变量
# ---------------------------------------------------------------------------
OHOS_TARGET="aarch64-linux-ohos"
CC="$OHOS_LLVM/bin/clang"
CXX="$OHOS_LLVM/bin/clang++"
AR="$OHOS_LLVM/bin/llvm-ar"
RANLIB="$OHOS_LLVM/bin/llvm-ranlib"

if [[ ! -x "$CC" ]]; then
    echo "❌ clang 不存在或不可执行: $CC" >&2
    exit 1
fi

# 公共编译参数
CFLAGS="--target=$OHOS_TARGET --sysroot=$OHOS_SYSROOT -fPIC -O2"
CXXFLAGS="$CFLAGS"
LDFLAGS="--target=$OHOS_TARGET --sysroot=$OHOS_SYSROOT"

# 并行度。nproc 是 GNU coreutils 的命令，macOS 上没有，退回 sysctl。
JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"

# 安装目标目录
INSTALL_PREFIX="$PROJECT_ROOT/third_party/ohos/aarch64"
mkdir -p "$INSTALL_PREFIX"

echo "=== 鸿蒙PC 依赖库交叉编译 ==="
echo "  SDK       : $OHOS_SDK_HOME"
echo "  NDK       : $OHOS_NDK"
echo "  Target    : $OHOS_TARGET"
echo "  Install to: $INSTALL_PREFIX"
echo ""

# 构建临时目录
BUILD_DIR="$PROJECT_ROOT/build-ohos-deps"
mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"

# ---------------------------------------------------------------------------
# 下载助手：多 URL 兜底 + SHA256 校验
# ---------------------------------------------------------------------------
# 上游站点常把旧版本移入 fossils/old 归档目录（zlib.net 尤其如此），单 URL
# 会静默拿到 404 页面；curl 默认不把 HTTP 错误当失败，配上 set -e 也拦不住，
# 结果是「下载成功 → tar 解包失败」这种误导性报错。因此这里：
#   1. 依次尝试多个 URL，用 --fail 让 HTTP 错误真正返回非 0；
#   2. 下载后校验 SHA256，不匹配即删文件并终止；
#   3. 任一步失败都 exit 1，不再往下走。
fetch() {
    local out="$1" sha="$2"; shift 2
    local urls=("$@") url

    if [[ -f "$out" ]]; then
        if echo "$sha  $out" | shasum -a 256 --check --status 2>/dev/null; then
            echo "  ✓ $out 已存在且校验通过，跳过下载"
            return 0
        fi
        echo "  ! $out 校验失败，重新下载"
        rm -f "$out"
    fi

    for url in "${urls[@]}"; do
        echo "  ↓ $url"
        if curl -fSL --connect-timeout 20 --retry 2 -o "$out" "$url"; then
            if echo "$sha  $out" | shasum -a 256 --check --status; then
                echo "  ✓ 校验通过"
                return 0
            fi
            echo "  ! SHA256 不匹配（期望 $sha，实际 $(shasum -a 256 "$out" | cut -d' ' -f1)）" >&2
            rm -f "$out"
        fi
    done

    echo "❌ 下载失败: $out（所有镜像均不可用或校验不通过）" >&2
    exit 1
}

# ---------------------------------------------------------------------------
# 3. zlib（OpenSSL 和 libssh2 的依赖）
# ---------------------------------------------------------------------------
echo "▶ 编译 zlib..."
ZLIB_VERSION="1.3.1"
ZLIB_TAR="zlib-$ZLIB_VERSION.tar.gz"
ZLIB_SHA="9a93b2b7dfdac77ceba5a558a580e74667dd6fede4585b91eefb60f03b72df23"
# zlib.net 根路径只留最新版，旧版在 fossils/；github 归档做二次兜底。
fetch "$ZLIB_TAR" "$ZLIB_SHA" \
    "https://zlib.net/fossils/$ZLIB_TAR" \
    "https://zlib.net/$ZLIB_TAR" \
    "https://github.com/madler/zlib/releases/download/v$ZLIB_VERSION/$ZLIB_TAR"

rm -rf "zlib-$ZLIB_VERSION"
tar -xzf "$ZLIB_TAR"
cd "zlib-$ZLIB_VERSION"

# zlib 的 configure 不是 autotools，靠环境变量识别交叉编译器。
CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS" RANLIB="$RANLIB" \
    ./configure --prefix="$INSTALL_PREFIX" --static
# AR 必须在 make 命令行上覆盖，不能靠环境变量：configure 的 Darwin 分支里
# 直接写死 `AR=libtool; ARFLAGS=-o`（不像 RANLIB 那样用 ${RANLIB-...} 取环境值），
# 而 Apple libtool 不认 aarch64 ELF —— 它既不报错也不归档，产出一个 96 字节的空
# libz.a，直到链接期才以「undefined symbol: gzread」这类误导性错误暴露出来。
# make 命令行变量优先级高于 Makefile 内的赋值，是唯一可靠的覆盖点。
ZLIB_MAKE_VARS=(AR="$AR" ARFLAGS="rcs" RANLIB="$RANLIB")
# 只要 libz.a：example/minigzip 是给宿主跑的测试程序，交叉编译时既链接不了也用不到。
make -j"$JOBS" "${ZLIB_MAKE_VARS[@]}" libz.a
make "${ZLIB_MAKE_VARS[@]}" install-libs
# install-libs 不装头文件（那是 install: 目标的活），手动补上 zlib.h/zconf.h。
mkdir -p "$INSTALL_PREFIX/include"
cp zlib.h zconf.h "$INSTALL_PREFIX/include/"

cd "$BUILD_DIR"
echo "✅ zlib 完成"

# ---------------------------------------------------------------------------
# 4. OpenSSL（libssh2 的依赖）
# ---------------------------------------------------------------------------
echo "▶ 编译 OpenSSL..."
OPENSSL_VERSION="3.0.15"
OPENSSL_TAR="openssl-$OPENSSL_VERSION.tar.gz"
OPENSSL_SHA="23c666d0edf20f14249b3d8f0368acaee9ab585b09e1de82107c66e1f3ec9533"
# openssl.org/source 只保留受支持分支的最新补丁版，GitHub Releases 更稳定。
fetch "$OPENSSL_TAR" "$OPENSSL_SHA" \
    "https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL_VERSION/$OPENSSL_TAR" \
    "https://www.openssl.org/source/$OPENSSL_TAR" \
    "https://www.openssl.org/source/old/3.0/$OPENSSL_TAR"

rm -rf "openssl-$OPENSSL_VERSION"
tar -xzf "$OPENSSL_TAR"
cd "openssl-$OPENSSL_VERSION"

# OpenSSL 的 Configure 脚本自动探测平台，我们用 linux-aarch64 + 自定义编译器。
#
# no-shared 只管 libssl/libcrypto 本身，**不影响 provider**：legacy provider
# 默认仍编成可动态加载的 providers/legacy.so，而它引用的 cast5/blowfish 等符号
# 在静态构建里没被导出，链接期直接报一串 undefined symbol。libssh2 用不到
# legacy provider（那是给 MD2/RC5 等废弃算法留的），故用 no-legacy + no-module
# 整体去掉可加载模块这条路径。
#   no-module —— 不构建任何可动态加载的 provider（.so/.dylib）
#   no-legacy —— 连 legacy provider 的源码也不编
#   no-dso    —— 沙箱里没有 dlopen 场景，顺带去掉 DSO 支持
CC="$CC" CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS" \
AR="$AR" RANLIB="$RANLIB" \
    ./Configure linux-aarch64 \
    --prefix="$INSTALL_PREFIX" \
    -fPIC \
    no-shared \
    no-module \
    no-legacy \
    no-dso \
    no-tests \
    --cross-compile-prefix="" \
    --sysroot="$OHOS_SYSROOT"

make -j"$JOBS"
make install_sw  # 只装库和头文件，跳过文档

cd "$BUILD_DIR"
echo "✅ OpenSSL 完成"

# ---------------------------------------------------------------------------
# 5. libssh2
# ---------------------------------------------------------------------------
echo "▶ 编译 libssh2..."
LIBSSH2_VERSION="1.11.1"
LIBSSH2_TAR="libssh2-$LIBSSH2_VERSION.tar.gz"
LIBSSH2_SHA="d9ec76cbe34db98eec3539fe2c899d26b0c837cb3eb466a56b0f109cabf658f7"
fetch "$LIBSSH2_TAR" "$LIBSSH2_SHA" \
    "https://www.libssh2.org/download/$LIBSSH2_TAR" \
    "https://github.com/libssh2/libssh2/releases/download/libssh2-$LIBSSH2_VERSION/$LIBSSH2_TAR"

rm -rf "libssh2-$LIBSSH2_VERSION"
tar -xzf "$LIBSSH2_TAR"
cd "libssh2-$LIBSSH2_VERSION"

mkdir -p build-ohos
cd build-ohos

# 强制 OpenSSL 后端 + 全量 PIC：
#   CRYPTO_BACKEND=OpenSSL —— 留空时 libssh2 自动探测，因 OHOS toolchain 的
#     CMAKE_FIND_ROOT_PATH 限制常找不到 OPENSSL_*_LIBRARY，回退到 mbedtls，
#     产物链出一堆 mbedtls_* 未定义符号（cube-shell 只链 OpenSSL）。
#   CMAKE_POSITION_INDEPENDENT_CODE —— toolchain 里虽已全局置 ON，这里再显式
#     传一次，确保 libssh2.a 可链进鸿蒙的 .so（否则报 "recompile with -fPIC"）。
#   OPENSSL_*_LIBRARY/INCLUDE_DIR 显式指到刚装好的静态库，绕开 find 失败。
cmake .. \
    -DCMAKE_TOOLCHAIN_FILE="$PROJECT_ROOT/cmake/toolchains/aarch64-linux-ohos.cmake" \
    -DCMAKE_INSTALL_PREFIX="$INSTALL_PREFIX" \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF \
    -DBUILD_EXAMPLES=OFF \
    -DBUILD_TESTING=OFF \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
    -DCRYPTO_BACKEND=OpenSSL \
    -DOPENSSL_ROOT_DIR="$INSTALL_PREFIX" \
    -DOPENSSL_INCLUDE_DIR="$INSTALL_PREFIX/include" \
    -DOPENSSL_CRYPTO_LIBRARY="$INSTALL_PREFIX/lib/libcrypto.a" \
    -DOPENSSL_SSL_LIBRARY="$INSTALL_PREFIX/lib/libssl.a" \
    -DZLIB_ROOT="$INSTALL_PREFIX"

cmake --build . -j"$JOBS"
cmake --install .

cd "$BUILD_DIR"
echo "✅ libssh2 完成"

# ---------------------------------------------------------------------------
# 6. yaml-cpp（可选：cube-shell 用 FetchContent 可自行构建，但预编译更快）
# ---------------------------------------------------------------------------
echo "▶ 编译 yaml-cpp..."
YAML_CPP_VERSION="0.8.0"
YAML_CPP_TAR="yaml-cpp-$YAML_CPP_VERSION.tar.gz"
# 与根 CMakeLists.txt 的 FetchContent URL_HASH 保持一致。
YAML_CPP_SHA="fbe74bbdcee21d656715688706da3c8becfd946d92cd44705cc6098bb23b3a16"
# gh-proxy 兜底：github 直连在国内环境常超时；内容有 SHA256 校验，镜像可信性不构成风险。
fetch "$YAML_CPP_TAR" "$YAML_CPP_SHA" \
    "https://github.com/jbeder/yaml-cpp/archive/refs/tags/$YAML_CPP_VERSION.tar.gz" \
    "https://gh-proxy.com/https://github.com/jbeder/yaml-cpp/archive/refs/tags/$YAML_CPP_VERSION.tar.gz"

rm -rf "yaml-cpp-$YAML_CPP_VERSION"
tar -xzf "$YAML_CPP_TAR"
cd "yaml-cpp-$YAML_CPP_VERSION"

mkdir -p build-ohos
cd build-ohos

cmake .. \
    -DCMAKE_TOOLCHAIN_FILE="$PROJECT_ROOT/cmake/toolchains/aarch64-linux-ohos.cmake" \
    -DCMAKE_INSTALL_PREFIX="$INSTALL_PREFIX" \
    -DCMAKE_BUILD_TYPE=Release \
    -DYAML_CPP_BUILD_TESTS=OFF \
    -DYAML_CPP_BUILD_TOOLS=OFF \
    -DYAML_CPP_BUILD_CONTRIB=OFF \
    -DYAML_BUILD_SHARED_LIBS=OFF

cmake --build . -j"$JOBS"
cmake --install .

cd "$BUILD_DIR"
echo "✅ yaml-cpp 完成"

# ---------------------------------------------------------------------------
# 完成
# ---------------------------------------------------------------------------
echo ""
echo "✅ 所有依赖编译完成！"
echo "   产物位置: $INSTALL_PREFIX"
echo ""
echo "下一步：配置 cube-shell（鸿蒙构建）"
echo "  cmake -B build-ohos \\"
echo "    -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/aarch64-linux-ohos.cmake \\"
echo "    -DCUBESHELL_PLATFORM_OHOS=ON \\"
echo "    -DLIBSSH2_INCLUDE_DIR=$INSTALL_PREFIX/include \\"
echo "    -DLIBSSH2_LIBRARY=$INSTALL_PREFIX/lib/libssh2.a \\"
echo "    -DOPENSSL_ROOT_DIR=$INSTALL_PREFIX \\"
echo "    -DCMAKE_PREFIX_PATH=<Qt-for-OHOS 路径> \\"
echo "    -DCMAKE_BUILD_TYPE=Release"
