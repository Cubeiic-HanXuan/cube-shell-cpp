#!/usr/bin/env python3
# macos_bundle_dylibs.py — 让 macdeployqt 之后的 .app 真正自包含、且无重复加载。
#
# macdeployqt 只做了大半工作，且 Homebrew Qt 下常因库路径解析不全留下三类问题，
# 本脚本确定性地补齐（不依赖 macdeployqt 的插件启发式）：
#   1. Qt 框架：按「实际引用闭包」决定去留 —— 缺则补打（QtSvg/QtDBus 等），无人引用
#      则删除（被剔除插件拖入的 Qml/Quick/VirtualKeyboard/Pdf 等死重）；并把每个框架的
#      id 与内部跨框架引用统一规范化成 @rpath（macdeployqt 没改干净的 homebrew 绝对 id
#      会让 @rpath 解析回本机 Qt，出现「Class ... implemented in both」双重加载）。
#   2. 非 Qt 的 Homebrew dylib（openssl/freerdp/ffmpeg/cjson/glib/...）：闭包兜底收编，
#      引用改写成 @rpath/<base>。
#   3. 剥掉所有 Mach-O 里指向 /opt/homebrew|/usr/local 的 LC_RPATH（链接时带入，是
#      双重加载的另一来源），并补 @executable_path/../Frameworks。
#
# 依赖解析用 otool -l 的 load commands，严格区分 LC_ID_DYLIB（自身 id，不是依赖）与
# LC_LOAD_DYLIB 系列（真正的依赖），避免把 id 误当依赖。
#
# 用法：python3 scripts/macos_bundle_dylibs.py path/to/cube-shell.app
# 幂等：重复运行不重复拷贝/改写/加 rpath；可安全在 macdeployqt 之后多次执行。

import os
import plistlib
import re
import shutil
import subprocess
import sys
from xml.parsers.expat import ExpatError

BREW_PREFIXES = ("/opt/homebrew/", "/usr/local/")
RPATH_ENTRY = "@executable_path/../Frameworks"
QT_FW_TAIL = re.compile(r"(Qt\w+)\.framework/Versions/")

LOAD_CMDS = ("LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB",
             "LC_LOAD_UPWARD_DYLIB")
MACHO_MAGIC = (b"\xfe\xed\xfa\xce", b"\xfe\xed\xfa\xcf",
               b"\xce\xfa\xed\xfe", b"\xcf\xfa\xed\xfe",
               b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca")


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True)


def is_macho(path):
    try:
        with open(path, "rb") as f:
            return f.read(4) in MACHO_MAGIC
    except OSError:
        return False


def parse_macho(path):
    """返回 (install_id, [依赖], [rpath])，基于 otool -l 的 load commands。"""
    out = run(["otool", "-l", path]).stdout
    fid, deps, rpaths = None, [], []
    cmd = None
    for line in out.splitlines():
        s = line.strip()
        if s.startswith("cmd "):
            cmd = s.split()[-1]
        elif s.startswith("name ") and cmd == "LC_ID_DYLIB":
            fid = s[5:].split(" (")[0]
        elif s.startswith("name ") and cmd in LOAD_CMDS:
            deps.append(s[5:].split(" (")[0])
        elif s.startswith("path ") and cmd == "LC_RPATH":
            rpaths.append(s[5:].split(" (")[0])
    return fid, deps, rpaths


def macho_files(app):
    """主 exe + PlugIns/Frameworks 下所有真实 Mach-O（按 magic 判定，跳过软链与
    CodeResources/头文件/静态库等非 Mach-O）。"""
    contents = os.path.join(app, "Contents")
    files = []
    exe_dir = os.path.join(contents, "MacOS")
    if os.path.isdir(exe_dir):
        for name in os.listdir(exe_dir):
            p = os.path.join(exe_dir, name)
            if os.path.isfile(p) and not os.path.islink(p) and is_macho(p):
                files.append(p)
    for sub in ("PlugIns", "Frameworks"):
        root = os.path.join(contents, sub)
        if not os.path.isdir(root):
            continue
        for dirpath, _d, filenames in os.walk(root):
            for fn in filenames:
                p = os.path.join(dirpath, fn)
                if not os.path.islink(p) and is_macho(p):
                    files.append(p)
    return files


def qt_install_libs():
    out = run(["qmake", "-query", "QT_INSTALL_LIBS"]).stdout.strip()
    return out if out and os.path.isdir(out) else "/opt/homebrew/lib"


def install_name_tool(args, path):
    res = run(["install_name_tool"] + args + [path])
    if res.returncode != 0:
        print(f"  install_name_tool {' '.join(args)} {os.path.basename(path)}: "
              f"{res.stderr.strip()}", file=sys.stderr)
    return res.returncode == 0


def qt_fw_name(dep):
    """若 dep 指向某 Qt 框架内的二进制，返回框架名（如 QtGui），否则 None。"""
    m = QT_FW_TAIL.search(dep)
    return m.group(1) if m else None


def qt_fw_rpath_ref(name):
    return f"@rpath/{name}.framework/Versions/A/{name}"


def is_brew_dylib_dep(dep):
    return dep.startswith(BREW_PREFIXES) and dep.endswith(".dylib") \
        and "/qt/lib/" not in dep and ".framework/" not in dep


# --- Qt 框架：闭包决定补打 / 删除 --------------------------------------------

def needed_qt_frameworks(app):
    """从 exe + 插件 + 已收编 brew 库出发，沿 Qt 框架引用求闭包（真正需要的框架集）。"""
    needed, queue, seen = set(), list(macho_files(app)), set()
    while queue:
        m = queue.pop()
        real = os.path.realpath(m)
        if real in seen:
            continue
        seen.add(real)
        _fid, deps, _rp = parse_macho(m)
        for dep in deps:
            name = qt_fw_name(dep)
            if name and name not in needed:
                needed.add(name)
                fw_bin = os.path.join(
                    app, "Contents", "Frameworks",
                    f"{name}.framework", "Versions", "A", name)
                if os.path.exists(fw_bin):
                    queue.append(fw_bin)
    return needed


def deploy_and_prune_qt_frameworks(app, qt_libs):
    frameworks_dir = os.path.join(app, "Contents", "Frameworks")
    needed = needed_qt_frameworks(app)

    # 删除无人引用的 Qt 框架（被已剔除插件拖入的死重）。
    for entry in sorted(os.listdir(frameworks_dir)):
        if not entry.endswith(".framework"):
            continue
        name = entry[:-len(".framework")]
        if name.startswith("Qt") and name not in needed:
            shutil.rmtree(os.path.join(frameworks_dir, entry), ignore_errors=True)
            print(f"   删除无用 Qt 框架 {entry}")

    # 补打缺失的。
    for name in sorted(needed):
        dst = os.path.join(frameworks_dir, f"{name}.framework")
        if os.path.isdir(dst):
            continue
        src = os.path.realpath(os.path.join(qt_libs, f"{name}.framework"))
        if not os.path.isdir(src):
            print(f"  警告：Qt 安装目录无 {name}.framework，跳过", file=sys.stderr)
            continue
        shutil.copytree(src, dst, symlinks=True)
        for r, _d, fs in os.walk(dst):
            for fn in fs:
                p = os.path.join(r, fn)
                if not os.path.islink(p):
                    os.chmod(p, 0o755)
        print(f"   补打 Qt 框架 {name}.framework")


# --- 非 Qt 的 Homebrew dylib：闭包收编 ----------------------------------------

def bundle_brew_dylibs(app):
    """收编非 Qt 的 Homebrew dylib。返回 Frameworks/ 下所有可用 dylib 的链接名集合
    （含 macdeployqt 已收编的 + 本函数新拷的），供引用改写按链接名匹配。

    命名要点：macdeployqt 收编时用的是**链接名**（如 libsharpyuv.0.dylib），而
    realpath 会解析成带版本号的真名（libsharpyuv.0.1.1.dylib）。引用改写必须按链接名
    匹配，否则 libwebp→libsharpyuv 这类传递引用会因名字对不上而漏改。故闭包按
    引用里的 as-written 路径记名，拷贝目标也用 as-written basename。"""
    frameworks = os.path.join(app, "Contents", "Frameworks")
    os.makedirs(frameworks, exist_ok=True)

    # 闭包：as-written 依赖路径集合（保留链接名）。
    closure, seen, queue = set(), set(), list(macho_files(app))
    while queue:
        macho = queue.pop()
        real = os.path.realpath(macho)
        if real in seen:
            continue
        seen.add(real)
        _fid, deps, _rp = parse_macho(macho)
        for dep in deps:
            if not is_brew_dylib_dep(dep):
                continue
            if not os.path.exists(os.path.realpath(dep)):
                print(f"  警告：依赖不存在，跳过 {dep}", file=sys.stderr)
                continue
            closure.add(dep)
            if os.path.realpath(dep) not in seen:
                queue.append(dep)

    # 拷贝（若 Frameworks 已有同名链接名则跳过——macdeployqt 可能已收编）。
    for dep in sorted(closure):
        base = os.path.basename(dep)          # as-written 链接名
        dest = os.path.join(frameworks, base)
        if not os.path.exists(dest):
            shutil.copy2(os.path.realpath(dep), dest)
            os.chmod(dest, 0o755)
            print(f"   收编 {base}")

    # 可用集合 = Frameworks 下所有 dylib 的链接名。
    return {fn for fn in os.listdir(frameworks)
            if fn.endswith(".dylib") and
            os.path.isfile(os.path.join(frameworks, fn))}


# --- 统一规范化引用 / id / rpath ----------------------------------------------

def normalize_references(app, bundled_brew):
    """把每个 Mach-O 的引用规范成 @rpath 形式：Qt 框架引用 -> @rpath/<Name>.framework/...，
    brew dylib 引用 -> @rpath/<base>。同时把 Qt 框架与 brew 库自身的 id 改正。"""
    frameworks = os.path.join(app, "Contents", "Frameworks")
    for macho in macho_files(app):
        _fid, deps, _rp = parse_macho(macho)
        for dep in deps:
            name = qt_fw_name(dep)
            if name:
                # 已是 @rpath 形式则不动；绝对/其它形式统一改写。
                want = qt_fw_rpath_ref(name)
                if dep != want and os.path.isdir(
                        os.path.join(frameworks, name + ".framework")):
                    install_name_tool(["-change", dep, want], macho)
            elif is_brew_dylib_dep(dep):
                base = os.path.basename(dep)   # as-written 链接名，与 Frameworks 内文件对应
                if base in bundled_brew and dep != f"@rpath/{base}":
                    install_name_tool(["-change", dep, f"@rpath/{base}"], macho)

    # Qt 框架与 brew 库自身 id 规范化。
    for macho in macho_files(app):
        fid, _d, _rp = parse_macho(macho)
        if fid is None:
            continue
        base = os.path.basename(macho)
        name = qt_fw_name(fid) or (base if base.startswith("Qt") else None)
        if name and macho.endswith(f"/{name}.framework/Versions/A/{name}"):
            want = qt_fw_rpath_ref(name)
            if fid != want:
                install_name_tool(["-id", want], macho)
        elif base in bundled_brew and fid != f"@rpath/{base}":
            install_name_tool(["-id", f"@rpath/{base}"], macho)


def fix_rpaths(app):
    for macho in macho_files(app):
        _fid, _d, rps = parse_macho(macho)
        for rp in rps:
            if rp.startswith(BREW_PREFIXES):
                install_name_tool(["-delete_rpath", rp], macho)
                print(f"   剥除 rpath {rp}  ({os.path.basename(macho)})")
        if RPATH_ENTRY not in parse_macho(macho)[2]:
            install_name_tool(["-add_rpath", RPATH_ENTRY], macho)


def macos_deployment_versions(macho):
    """读取所有架构切片的最低 macOS 版本，不把 SDK/tool 版本当作部署目标。"""
    result = run(["otool", "-l", macho])
    if result.returncode:
        raise ValueError(f"otool 无法读取 {macho}: {result.stderr.strip()}")
    versions, cmd = [], None
    for line in result.stdout.splitlines():
        fields = line.strip().split()
        if len(fields) != 2:
            continue
        if fields[0] == "cmd":
            cmd = fields[1]
        elif ((cmd == "LC_BUILD_VERSION" and fields[0] == "minos") or
              (cmd == "LC_VERSION_MIN_MACOSX" and fields[0] == "version")):
            versions.append(fields[1])
    if not versions:
        raise ValueError(f"无法确定最低 macOS 版本: {macho}")
    return versions


def version_tuple(version):
    parts = tuple(int(part) for part in version.split("."))
    return parts + (0,) * max(0, 3 - len(parts))


def validate_macos_target(app):
    try:
        with open(os.path.join(app, "Contents", "Info.plist"), "rb") as f:
            minimum = plistlib.load(f)["LSMinimumSystemVersion"]
        target = version_tuple(minimum)
        incompatible = []
        for macho in macho_files(app):
            for version in macos_deployment_versions(macho):
                if version_tuple(version) > target:
                    incompatible.append((macho, version))
    except (OSError, KeyError, ValueError, TypeError, AttributeError, ExpatError) as error:
        print(f"  无法验证 macOS 部署目标: {error}", file=sys.stderr)
        return False
    if incompatible:
        print(f"  声明支持 macOS {minimum}，但以下二进制要求更高的系统版本：", file=sys.stderr)
        for macho, version in incompatible:
            print(f"    {os.path.relpath(macho, app)} -> macOS {version}", file=sys.stderr)
        print("  请使用兼容所声明最低系统版本的依赖重新构建，停止发布此包。", file=sys.stderr)
        return False
    print(f"  主程序及随包依赖的最低系统版本均不高于 macOS {minimum}。")
    return True


def validate(app):
    leftover = []
    for macho in macho_files(app):
        fid, deps, rps = parse_macho(macho)
        for dep in deps + ([fid] if fid else []):
            if dep and dep.startswith(BREW_PREFIXES):
                leftover.append((macho, dep))
        for rp in rps:
            if rp.startswith(BREW_PREFIXES):
                leftover.append((macho, "RPATH:" + rp))
    if leftover:
        print(f"  仍有 {len(leftover)} 处 Homebrew 残留：", file=sys.stderr)
        for m, d in leftover[:20]:
            print(f"    {os.path.relpath(m, app)} -> {d}", file=sys.stderr)
        return False
    print("  无 Homebrew 引用/id/rpath 残留。")
    return validate_macos_target(app)


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    app = sys.argv[1]
    if not os.path.isdir(os.path.join(app, "Contents")):
        print(f"错误：不是有效 .app：{app}", file=sys.stderr)
        return 2

    print("== [a] Qt 框架：补缺失 / 删多余 ==")
    deploy_and_prune_qt_frameworks(app, qt_install_libs())

    print("== [b] 收编非 Qt 的 Homebrew dylib ==")
    bundled = bundle_brew_dylibs(app)

    print("== [c] 规范化引用与 id（@rpath）==")
    normalize_references(app, bundled)

    print("== [d] 规整 rpath（补 bundle 内 / 剥 homebrew）==")
    fix_rpaths(app)

    print("== [e] 校验 ==")
    ok = validate(app)
    print("完成。" if ok else "校验失败，未生成可发布的应用包。", file=sys.stdout if ok else sys.stderr)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
