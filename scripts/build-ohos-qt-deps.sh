#!/usr/bin/env bash
# build-ohos-qt-deps.sh — 交叉编译 Qt for HarmonyOS 运行期缺失的第三方动态库
#
# 背景：Qt for OHOS 的预编译 libQt6Core/Gui/Network.so 是动态链接下列第三方库的，
#       但 Qt 安装包与鸿蒙系统都不附带它们。缺了会导致 libqohos.so dlopen 失败，
#       ArkTS 侧 `import qpa from 'libqohos.so'` 得到 undefined，应用启动即崩
#       (jscrash: Cannot read property handleAbilityStageOnCreate of undefined)。
#
#   libQt6Gui.so     → libfontconfig / libfreetype / libpng16
#   libQt6Network.so → libbrotlidec / libbrotlicommon
#   libQt6Core.so    → libicui18n / libicuuc / libicudata   (ICU 78, 符号后缀 _78)
#   (libohenvironment / libohfileuri / libtime_service_ndk 是 OHOS 系统 NDK 库,由系统提供,无需打包)
#
# 本脚本用 OHOS NDK 把它们交叉编译成 aarch64-linux-ohos 的 .so,装到 --prefix,
# 再用 --install-hap 以「裸名 + SONAME 名」两套文件名拷进 HAP 的 entry/libs/arm64-v8a/。
#   · 裸名  (libfreetype.so)   —— Qt 的 NEEDED 引用名
#   · SONAME(libfreetype.so.6) —— 这些库彼此之间 NEEDED 引用名; OHOS 按文件名 dlopen,两者都得在
#
# 用法：
#   ./scripts/build-ohos-qt-deps.sh                  # 交叉编译到默认前缀(见下)
#   ./scripts/build-ohos-qt-deps.sh --install-hap    # 编译 + 拷进 build-ohos/hap/entry/libs/arm64-v8a/
#   ./scripts/build-ohos-qt-deps.sh --clean          # 删掉构建/源码缓存重来
#
# 环境变量(都有默认值):
#   OHOS_NDK       OHOS Native NDK 目录(默认取 DevEco 自带 SDK 的 native/)
#   QT_DEPS_PREFIX 安装前缀(默认 third_party/ohos-qt-deps/aarch64)
#   HAP_LIBS_DIR   --install-hap 目标(默认 build-ohos/hap/entry/libs/arm64-v8a)
#
# 依赖：curl / tar / cmake / clang(OHOS NDK) / meson + ninja(fontconfig 用,见下自动探测)。

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

# ---------------------------------------------------------------------------
# 参数
# ---------------------------------------------------------------------------
DO_INSTALL_HAP=0
DO_CLEAN=0
for arg in "$@"; do
    case "$arg" in
        --install-hap) DO_INSTALL_HAP=1 ;;
        --clean)       DO_CLEAN=1 ;;
        -h|--help)     sed -n '2,40p' "$0"; exit 0 ;;
        *) echo "未知参数: $arg(支持 --install-hap / --clean / --help)" >&2; exit 1 ;;
    esac
done

# ---------------------------------------------------------------------------
# 路径
# ---------------------------------------------------------------------------
OHOS_NDK="${OHOS_NDK:-/Applications/DevEco-Studio.app/Contents/sdk/default/openharmony/native}"
PREFIX="${QT_DEPS_PREFIX:-$PROJECT_ROOT/third_party/ohos-qt-deps/aarch64}"
HAP_LIBS_DIR="${HAP_LIBS_DIR:-$PROJECT_ROOT/build-ohos/hap/entry/libs/arm64-v8a}"
WORK="$PROJECT_ROOT/build-ohos-qt-deps"   # 下载与构建缓存(可删,可复用)
HOST_ICU="$WORK/icu-host"                  # ICU 交叉编译所需的宿主机工具

fail() { echo "ERROR: $*" >&2; exit 1; }   # 英文,绕开 macOS bash3.2 多字节展开 bug

[[ -d "$OHOS_NDK/llvm" ]]    || fail "OHOS NDK not found: $OHOS_NDK (set OHOS_NDK)"
[[ -d "$OHOS_NDK/sysroot" ]] || fail "OHOS sysroot not found: $OHOS_NDK/sysroot"

OHOS_LLVM="$OHOS_NDK/llvm"
SYSROOT="$OHOS_NDK/sysroot"
TARGET="aarch64-linux-ohos"
CC="$OHOS_LLVM/bin/clang"
CXX="$OHOS_LLVM/bin/clang++"
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 8)"

# 目标架构的 sysroot 库目录(zlib 等系统库)
SYSROOT_LIB="$SYSROOT/usr/lib/$TARGET"
[[ -d "$SYSROOT_LIB" ]] || SYSROOT_LIB="$SYSROOT/usr/lib/aarch64-linux-ohos"

# meson + ninja(fontconfig 用 meson 构建; brew 或 pip --user 装的都认)
export PATH="$HOME/Library/Python/3.13/bin:$HOME/.local/bin:$PATH"
MESON="$(command -v meson || true)"
NINJA="$(command -v ninja || true)"

mkdir -p "$WORK" "$PREFIX"

[[ "$DO_CLEAN" == 1 ]] && { echo "清理 $WORK"; rm -rf "$WORK"; mkdir -p "$WORK"; }

echo "=== Qt for HarmonyOS 第三方依赖交叉编译 ==="
echo "  OHOS NDK : $OHOS_NDK"
echo "  目标     : $TARGET"
echo "  安装前缀 : $PREFIX"
echo ""

cd "$WORK"

# ---------------------------------------------------------------------------
# 下载助手:多 URL 兜底 + SHA256 校验(与 build-ohos-deps.sh 同款)
# ---------------------------------------------------------------------------
fetch() {
    local out="$1" sha="$2"; shift 2
    local url
    if [[ -f "$out" ]] && echo "$sha  $out" | shasum -a 256 --check --status 2>/dev/null; then
        echo "  ✓ $out(已存在,校验通过)"
        return 0
    fi
    rm -f "$out"
    for url in "$@"; do
        echo "  ↓ $url"
        if curl -fSL --connect-timeout 20 --retry 2 -o "$out" "$url"; then
            if echo "$sha  $out" | shasum -a 256 --check --status; then
                echo "  ✓ 校验通过"; return 0
            fi
            echo "  ! SHA256 不匹配" >&2; rm -f "$out"
        fi
    done
    fail "下载失败: $out"
}

# 通用 cmake 交叉配置参数(显式给编译器,不走 toolchain 文件——它不认 DevEco 的
# default/openharmony/native 布局)
cmake_cross() {
    cmake "$1" \
      -DCMAKE_SYSTEM_NAME=OHOS -DCMAKE_SYSTEM_PROCESSOR=aarch64 \
      -DCMAKE_C_COMPILER="$CC" -DCMAKE_CXX_COMPILER="$CXX" \
      -DCMAKE_C_FLAGS="--target=$TARGET --sysroot=$SYSROOT -fPIC" \
      -DCMAKE_CXX_FLAGS="--target=$TARGET --sysroot=$SYSROOT -fPIC" \
      -DCMAKE_EXE_LINKER_FLAGS="--target=$TARGET --sysroot=$SYSROOT" \
      -DCMAKE_SHARED_LINKER_FLAGS="--target=$TARGET --sysroot=$SYSROOT" \
      -DCMAKE_INSTALL_PREFIX="$PREFIX" -DCMAKE_BUILD_TYPE=Release \
      "${@:2}"
}

# 装好后存在即跳过(增量):用法 skip_if_done <标志文件> || { ...构建...; touch 标志 }
MARK_DIR="$WORK/.done"; mkdir -p "$MARK_DIR"

# ===========================================================================
# 1. brotli  → libbrotlicommon.so / libbrotlidec.so   (libQt6Network 需要)
# ===========================================================================
if [[ -f "$MARK_DIR/brotli" ]]; then echo "■ brotli(已完成,跳过)"; else
echo "▶ brotli 1.1.0"
fetch "brotli-1.1.0.tar.gz" "e720a6ca29428b803f4ad165371771f5398faba397edf6778837a18599ea13ff" \
  "https://github.com/google/brotli/archive/refs/tags/v1.1.0.tar.gz" \
  "https://gh-proxy.com/https://github.com/google/brotli/archive/refs/tags/v1.1.0.tar.gz"
rm -rf brotli-1.1.0 && tar -xzf brotli-1.1.0.tar.gz
cmake_cross "brotli-1.1.0" -B brotli-1.1.0/build \
  -DBUILD_SHARED_LIBS=ON -DBROTLI_DISABLE_TESTS=ON -DBROTLI_BUILD_TOOLS=OFF \
  > brotli-cfg.log 2>&1 || { tail -20 brotli-cfg.log; fail "brotli configure"; }
cmake --build brotli-1.1.0/build -j"$JOBS" > brotli-build.log 2>&1 || { tail -20 brotli-build.log; fail "brotli build"; }
cmake --install brotli-1.1.0/build > /dev/null 2>&1
touch "$MARK_DIR/brotli"; echo "✅ brotli 完成"
fi

# ===========================================================================
# 2. libpng  → libpng16.so   (libQt6Gui 需要; 依赖系统 zlib)
# ===========================================================================
if [[ -f "$MARK_DIR/png" ]]; then echo "■ libpng(已完成,跳过)"; else
echo "▶ libpng 1.6.43"
fetch "libpng-1.6.43.tar.gz" "e804e465d4b109b5ad285a8fb71f0dd3f74f0068f91ce3cdfde618180c174925" \
  "https://download.sourceforge.net/libpng/libpng-1.6.43.tar.gz" \
  "https://github.com/pnggroup/libpng/archive/refs/tags/v1.6.43.tar.gz"
rm -rf libpng-1.6.43 && tar -xzf libpng-1.6.43.tar.gz
cmake_cross "libpng-1.6.43" -B libpng-1.6.43/build \
  -DPNG_SHARED=ON -DPNG_STATIC=OFF -DPNG_TESTS=OFF -DPNG_TOOLS=OFF \
  -DPNG_HARDWARE_OPTIMIZATIONS=OFF \
  -DZLIB_LIBRARY="$SYSROOT_LIB/libz.so" -DZLIB_INCLUDE_DIR="$SYSROOT/usr/include" \
  > png-cfg.log 2>&1 || { tail -20 png-cfg.log; fail "libpng configure"; }
cmake --build libpng-1.6.43/build -j"$JOBS" > png-build.log 2>&1 || { tail -20 png-build.log; fail "libpng build"; }
cmake --install libpng-1.6.43/build > /dev/null 2>&1
touch "$MARK_DIR/png"; echo "✅ libpng 完成"
fi

# ===========================================================================
# 3. expat   → libexpat.so   (fontconfig 解析 fonts.conf 需要)
# ===========================================================================
if [[ -f "$MARK_DIR/expat" ]]; then echo "■ expat(已完成,跳过)"; else
echo "▶ expat 2.6.4"
fetch "expat-2.6.4.tar.gz" "fd03b7172b3bd7427a3e7a812063f74754f24542429b634e0db6511b53fb2278" \
  "https://github.com/libexpat/libexpat/releases/download/R_2_6_4/expat-2.6.4.tar.gz" \
  "https://gh-proxy.com/https://github.com/libexpat/libexpat/releases/download/R_2_6_4/expat-2.6.4.tar.gz"
rm -rf expat-2.6.4 && tar -xzf expat-2.6.4.tar.gz
cmake_cross "expat-2.6.4" -B expat-2.6.4/build \
  -DBUILD_SHARED_LIBS=ON -DEXPAT_BUILD_TESTS=OFF -DEXPAT_BUILD_TOOLS=OFF \
  -DEXPAT_BUILD_EXAMPLES=OFF -DEXPAT_BUILD_DOCS=OFF \
  > expat-cfg.log 2>&1 || { tail -20 expat-cfg.log; fail "expat configure"; }
cmake --build expat-2.6.4/build -j"$JOBS" > expat-build.log 2>&1 || { tail -20 expat-build.log; fail "expat build"; }
cmake --install expat-2.6.4/build > /dev/null 2>&1
touch "$MARK_DIR/expat"; echo "✅ expat 完成"
fi

# ===========================================================================
# 4. freetype → libfreetype.so   (libQt6Gui 需要; 依赖 png + brotli + zlib)
# ===========================================================================
if [[ -f "$MARK_DIR/freetype" ]]; then echo "■ freetype(已完成,跳过)"; else
echo "▶ freetype 2.13.2"
fetch "freetype-2.13.2.tar.gz" "427201f5d5151670d05c1f5b45bef5dda1f2e7dd971ef54f0feaaa7ffd2ab90c" \
  "https://github.com/freetype/freetype/archive/refs/tags/VER-2-13-2.tar.gz" \
  "https://download.savannah.gnu.org/releases/freetype/freetype-2.13.2.tar.gz"
rm -rf freetype-2.13.2 freetype-VER-2-13-2 && tar -xzf freetype-2.13.2.tar.gz
[[ -d freetype-VER-2-13-2 ]] && mv freetype-VER-2-13-2 freetype-2.13.2
cmake_cross "freetype-2.13.2" -B freetype-2.13.2/build \
  -DCMAKE_PREFIX_PATH="$PREFIX" \
  -DBUILD_SHARED_LIBS=ON \
  -DFT_DISABLE_ZLIB=FALSE -DZLIB_LIBRARY="$SYSROOT_LIB/libz.so" -DZLIB_INCLUDE_DIR="$SYSROOT/usr/include" \
  -DFT_DISABLE_BZIP2=TRUE -DFT_DISABLE_HARFBUZZ=TRUE \
  -DFT_REQUIRE_PNG=TRUE -DPNG_LIBRARY="$PREFIX/lib/libpng16.so" -DPNG_PNG_INCLUDE_DIR="$PREFIX/include" \
  -DFT_REQUIRE_BROTLI=TRUE \
  > ft-cfg.log 2>&1 || { tail -20 ft-cfg.log; fail "freetype configure"; }
cmake --build freetype-2.13.2/build -j"$JOBS" > ft-build.log 2>&1 || { tail -20 ft-build.log; fail "freetype build"; }
cmake --install freetype-2.13.2/build > /dev/null 2>&1
touch "$MARK_DIR/freetype"; echo "✅ freetype 完成"
fi

# ===========================================================================
# 5. fontconfig → libfontconfig.so   (libQt6Gui 需要; 依赖 freetype + expat; meson 构建)
# ===========================================================================
if [[ -f "$MARK_DIR/fontconfig" ]]; then echo "■ fontconfig(已完成,跳过)"; else
echo "▶ fontconfig 2.15.0"
[[ -n "$MESON" && -n "$NINJA" ]] || fail "fontconfig 需要 meson + ninja(brew install meson ninja 或 pip3 install --user meson ninja)"
fetch "fontconfig-2.15.0.tar.gz" "cdebb4b805d33e9bdefcc0ef9743db638d2acb21139bbe1a6a85878d4c3e8c9e" \
  "https://gitlab.freedesktop.org/fontconfig/fontconfig/-/archive/2.15.0/fontconfig-2.15.0.tar.gz" \
  "https://www.freedesktop.org/software/fontconfig/release/fontconfig-2.15.0.tar.gz"
rm -rf fontconfig-2.15.0 && tar -xzf fontconfig-2.15.0.tar.gz
# meson cross-file
cat > ohos-cross.ini <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
ar = '$OHOS_LLVM/bin/llvm-ar'
strip = '$OHOS_LLVM/bin/llvm-strip'

[built-in options]
c_args = ['--target=$TARGET', '--sysroot=$SYSROOT', '-fPIC', '-I$PREFIX/include', '-I$PREFIX/include/freetype2']
c_link_args = ['--target=$TARGET', '--sysroot=$SYSROOT', '-L$PREFIX/lib']
cpp_args = ['--target=$TARGET', '--sysroot=$SYSROOT', '-fPIC']
cpp_link_args = ['--target=$TARGET', '--sysroot=$SYSROOT', '-L$PREFIX/lib']

[host_machine]
system = 'ohos'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'

[properties]
sys_root = '$SYSROOT'
EOF
rm -rf fontconfig-2.15.0/build
PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig" \
meson setup fontconfig-2.15.0/build fontconfig-2.15.0 --cross-file ohos-cross.ini \
  --prefix="$PREFIX" --buildtype=release \
  -Ddoc=disabled -Dtests=disabled -Dtools=disabled -Dnls=disabled \
  > fc-meson.log 2>&1 || { tail -25 fc-meson.log; fail "fontconfig meson setup"; }
meson compile -C fontconfig-2.15.0/build > fc-build.log 2>&1 || { tail -25 fc-build.log; fail "fontconfig build"; }
meson install -C fontconfig-2.15.0/build > /dev/null 2>&1
touch "$MARK_DIR/fontconfig"; echo "✅ fontconfig 完成"
fi

# ===========================================================================
# 6. ICU 78  → libicui18n.so / libicuuc.so / libicudata.so   (libQt6Core 需要, 符号后缀 _78)
#    交叉编译需先用宿主机编译器建一套 host 工具(genrb/pkgdata 等)生成数据文件。
# ===========================================================================
if [[ -f "$MARK_DIR/icu" ]]; then echo "■ ICU(已完成,跳过)"; else
echo "▶ ICU 78.1(libQt6Core 引用的符号后缀为 _78,版本必须匹配)"
fetch "icu4c-78.1-sources.tgz" "6217f58ca39b23127605cfc6c7e0d3475fe4b0d63157011383d716cb41617886" \
  "https://github.com/unicode-org/icu/releases/download/release-78.1/icu4c-78.1-sources.tgz" \
  "https://gh-proxy.com/https://github.com/unicode-org/icu/releases/download/release-78.1/icu4c-78.1-sources.tgz"
rm -rf icu && mkdir icu && tar -xzf icu4c-78.1-sources.tgz -C icu --strip-components=1

# 6a. host 工具(干净的宿主编译器,不带 OHOS 变量)
if [[ ! -x "$HOST_ICU/bin/genrb" ]]; then
  echo "  · 先编宿主机 ICU 工具(生成数据用)"
  rm -rf icu/build-host && mkdir icu/build-host
  ( cd icu/build-host
    env -i PATH="/usr/bin:/bin:/usr/local/bin:/opt/homebrew/bin" HOME="$HOME" \
      ../source/configure --prefix="$HOST_ICU" \
        --enable-shared=no --enable-static=yes --disable-tests --disable-samples \
        > ../../icu-host-cfg.log 2>&1 || { tail -20 ../../icu-host-cfg.log; exit 1; }
    env -i PATH="/usr/bin:/bin:/usr/local/bin:/opt/homebrew/bin" HOME="$HOME" \
      make -j"$JOBS" > ../../icu-host-build.log 2>&1 || { tail -25 ../../icu-host-build.log; exit 1; }
  ) || fail "ICU host tools build"
fi

# 6b. 交叉编目标库(共享, 数据打进 libicudata.so)
rm -rf icu/build-ohos && mkdir icu/build-ohos
( cd icu/build-ohos
  CC="$CC" CXX="$CXX" \
  CFLAGS="--target=$TARGET --sysroot=$SYSROOT -fPIC -O2" \
  CXXFLAGS="--target=$TARGET --sysroot=$SYSROOT -fPIC -O2 -std=c++17" \
  LDFLAGS="--target=$TARGET --sysroot=$SYSROOT" \
  ../source/configure --host="$TARGET" \
    --with-cross-build="$WORK/icu/build-host" \
    --prefix="$PREFIX" \
    --enable-shared=yes --enable-static=no \
    --disable-tests --disable-samples --disable-extras --disable-icuio \
    --with-data-packaging=library \
    > ../../icu-cfg.log 2>&1 || { tail -25 ../../icu-cfg.log; exit 1; }
  make -j"$JOBS" > ../../icu-build.log 2>&1 || { tail -25 ../../icu-build.log; exit 1; }
  make install > /dev/null 2>&1
) || fail "ICU ohos build"
touch "$MARK_DIR/icu"; echo "✅ ICU 完成"
fi

# ===========================================================================
# 汇总 + 校验:Qt 需要的 9 个裸名 .so 必须都在
# ===========================================================================
REQUIRED=(libbrotlicommon libbrotlidec libpng16 libfreetype libexpat libfontconfig libicudata libicui18n libicuuc)
echo ""
echo "=== 产物校验($PREFIX/lib) ==="
missing=0
for b in "${REQUIRED[@]}"; do
  if [[ -f "$PREFIX/lib/$b.so" ]]; then
    printf "  ✓ %s\n" "$b.so"
  else
    printf "  ✗ 缺 %s\n" "$b.so"; missing=1
  fi
done
[[ "$missing" == 0 ]] || fail "有库缺失,见上方日志(build-ohos-qt-deps/*.log)"

# ===========================================================================
# --install-hap:以「裸名 + SONAME 名」两套文件名拷进 HAP libs 目录
#   HAP 打包不支持软链,且 OHOS 按文件名 dlopen——Qt 按裸名找,这批库彼此按 SONAME
#   名找,两种名字都得是真实文件副本。
# ===========================================================================
if [[ "$DO_INSTALL_HAP" == 1 ]]; then
  [[ -d "$HAP_LIBS_DIR" ]] || fail "HAP libs 目录不存在: $HAP_LIBS_DIR(先跑 scripts/build-ohos-app.sh --hap 生成工程)"
  echo ""
  echo "=== 拷入 HAP libs: $HAP_LIBS_DIR ==="
  RD="$OHOS_LLVM/bin/llvm-readelf"
  for b in "${REQUIRED[@]}"; do
    real="$(cd "$PREFIX/lib" && ls "$b.so".*.* 2>/dev/null | grep -vE '\.so$' | sort -V | tail -1)"
    [[ -n "$real" ]] || real="$b.so"
    # 读 SONAME(没有就用裸名)
    soname="$("$RD" -d "$PREFIX/lib/$real" 2>/dev/null | grep -i soname | grep -oE 'lib[A-Za-z0-9_+]+\.so[0-9.]*' | head -1)"
    [[ -n "$soname" ]] || soname="$b.so"
    cp "$PREFIX/lib/$real" "$HAP_LIBS_DIR/$b.so"
    [[ "$soname" != "$b.so" ]] && cp "$PREFIX/lib/$real" "$HAP_LIBS_DIR/$soname"
    echo "  $real → $b.so$( [[ "$soname" != "$b.so" ]] && echo " + $soname" )"
  done
  echo "✅ 已拷入。重新打 HAP 即可:"
  echo "   cd build-ohos/hap && DEVECO_SDK_HOME=/Applications/DevEco-Studio.app/Contents/sdk \\"
  echo "   /Applications/DevEco-Studio.app/Contents/tools/hvigor/bin/hvigorw assembleHap \\"
  echo "     --mode module -p product=default -p buildMode=release --no-daemon"
fi

echo ""
echo "✅ 全部第三方依赖编译完成: $PREFIX/lib"
