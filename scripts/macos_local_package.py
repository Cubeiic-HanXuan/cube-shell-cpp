#!/usr/bin/env python3
"""Strict, staging-only helpers for build-macos-local.sh; not used by CI."""

import argparse
import datetime
import json
import os
from pathlib import Path
import plistlib
import re
import runpy
import secrets
import shutil
import stat
import subprocess
import sys
import time
from xml.parsers.expat import ExpatError

MACHO_MAGIC = {b"\xfe\xed\xfa\xce", b"\xce\xfa\xed\xfe", b"\xfe\xed\xfa\xcf",
               b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca"}
LOAD_COMMANDS = {"LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB", "LC_LOAD_UPWARD_DYLIB"}
SYSTEM_PREFIXES = ("/System/Library/", "/usr/lib/")


class PackageError(RuntimeError):
    pass


def checked_run(command):
    result = subprocess.run([str(arg) for arg in command], capture_output=True, text=True)
    if result.returncode:
        raise PackageError(f"命令失败 ({result.returncode}): {' '.join(map(str, command))}\n{result.stderr.strip()}")
    return result


def parse_macho(output):
    dependencies, rpaths, versions = [], [], []
    install_id, command = None, None
    for line in output.splitlines():
        text = line.strip()
        if text.startswith("cmd "):
            command = text[4:]
        elif text.startswith("name "):
            name = text[5:].split(" (offset ")[0]
            if command == "LC_ID_DYLIB":
                install_id = name
            elif command in LOAD_COMMANDS:
                dependencies.append(name)
        elif text.startswith("path ") and command == "LC_RPATH":
            rpaths.append(text[5:].split(" (offset ")[0])
        elif text.startswith("minos ") and command == "LC_BUILD_VERSION":
            versions.append(text.split()[1])
        elif text.startswith("version ") and command == "LC_VERSION_MIN_MACOSX":
            versions.append(text.split()[1])
    return install_id, dependencies, rpaths, versions


def read_macho(path):
    return parse_macho(checked_run(["otool", "-l", path]).stdout)


def macho_files(app):
    files = []
    for name in ("MacOS", "Frameworks", "PlugIns"):
        root = app / "Contents" / name
        if not root.exists():
            continue
        for directory, _, names in os.walk(root, followlinks=False):
            for name in names:
                path = Path(directory) / name
                if path.is_symlink() or not path.is_file():
                    continue
                with path.open("rb") as source:
                    if source.read(4) in MACHO_MAGIC:
                        files.append(path)
    return files


def copy_clean(source, destination, source_root):
    """Copy data/mode only, never ACLs, flags, provenance or old bundle signatures."""
    mode = source.lstat().st_mode
    if stat.S_ISLNK(mode):
        target = os.readlink(source)
        if os.path.isabs(target) or not source.resolve().is_relative_to(source_root):
            raise PackageError(f"编译产物含包外符号链接: {source} -> {target}")
        destination.symlink_to(target)
    elif stat.S_ISDIR(mode):
        destination.mkdir(mode=0o755)
        for child in source.iterdir():
            if child.name != "_CodeSignature":
                copy_clean(child, destination / child.name, source_root)
    elif stat.S_ISREG(mode):
        shutil.copyfile(source, destination)
        destination.chmod(stat.S_IMODE(mode) | stat.S_IRUSR | stat.S_IWUSR)
    else:
        raise PackageError(f"不支持的编译产物类型: {source}")


def prepare_app(source, destination):
    source = source.resolve()
    if destination.exists() or destination.is_symlink():
        raise PackageError(f"临时应用目录必须是全新的，拒绝覆盖: {destination}")
    parts = ("Info.plist", "MacOS", "Resources")
    for name in parts:
        if not (source / "Contents" / name).exists():
            raise PackageError(f"缺少干净编译产物: {source / 'Contents' / name}")
    (destination / "Contents").mkdir(parents=True)
    for name in parts:
        copy_clean(source / "Contents" / name, destination / "Contents" / name, source)


def load_info(app):
    with (app / "Contents/Info.plist").open("rb") as source:
        info = plistlib.load(source)
    name = info.get("CFBundleExecutable", "")
    if not name or Path(name).name != name:
        raise PackageError("Info.plist 的 CFBundleExecutable 无效")
    return info, app / "Contents/MacOS" / name


def expand_path(value, loader, executable):
    if value == "@loader_path" or value.startswith("@loader_path/"):
        return Path(str(loader.parent) + value[len("@loader_path"):])
    if value == "@executable_path" or value.startswith("@executable_path/"):
        return Path(str(executable.parent) + value[len("@executable_path"):])
    if value.startswith("/"):
        return Path(value)
    return None


def inside(path, app):
    return path is not None and path.resolve().is_relative_to(app)


def normalize_app(app, bundler):
    helpers = runpy.run_path(str(bundler), run_name="local_bundle_normalizer")
    # All legacy helpers share these globals. Make ignored tool failures fatal
    # only in this local process, without changing the shared bundling script.
    helpers["main"].__globals__["run"] = checked_run
    helpers["deploy_and_prune_qt_frameworks"](str(app), helpers["qt_install_libs"]())
    libraries = helpers["bundle_brew_dylibs"](str(app))
    helpers["normalize_references"](str(app), libraries)
    helpers["fix_rpaths"](str(app))

    _, executable = load_info(app)
    for path in macho_files(app):
        _, _, rpaths, _ = read_macho(path)
        for rpath in rpaths:
            if not inside(expand_path(rpath, path, executable), app):
                checked_run(["install_name_tool", "-delete_rpath", rpath, path])


def version_tuple(value):
    if not isinstance(value, str) or not re.fullmatch(r"\d+(?:\.\d+){0,2}", value):
        raise PackageError(f"无效系统版本: {value!r}")
    parts = tuple(map(int, value.split(".")))
    return parts + (0,) * (3 - len(parts))


def validate_app(app, architecture, target):
    app = app.resolve()
    info, executable = load_info(app)
    if not executable.is_file() or not os.access(executable, os.X_OK):
        raise PackageError(f"主程序不存在或不可执行: {executable}")
    if version_tuple(info.get("LSMinimumSystemVersion")) != version_tuple(target):
        raise PackageError("Info.plist 最低系统版本与本机部署目标不一致")
    if not info.get("NSMicrophoneUsageDescription"):
        raise PackageError("缺少麦克风用途声明")
    for relative in ("Contents/PlugIns/platforms/libqcocoa.dylib",
                     "Contents/PlugIns/multimedia/libdarwinmediaplugin.dylib"):
        if not (app / relative).is_file():
            raise PackageError(f"缺少必要 Qt 插件: {relative}")
    symbols = checked_run(["nm", "-gU", executable]).stdout
    if "QDarwinMicrophonePermissionPlugin" not in symbols:
        raise PackageError("主程序未链接麦克风权限插件")

    files = macho_files(app)
    metadata = {path: read_macho(path) for path in files}
    if executable not in metadata:
        raise PackageError("主程序不是可识别的 Mach-O 文件")
    for path in app.rglob("*"):
        if path.is_symlink() and (not path.exists() or not inside(path, app)):
            raise PackageError(f"无效或指向包外的符号链接: {path.relative_to(app)}")

    main_rpaths = metadata[executable][2]
    for path, (install_id, dependencies, rpaths, versions) in metadata.items():
        archs = checked_run(["lipo", "-archs", path]).stdout.split()
        if architecture not in archs:
            raise PackageError(f"架构不匹配: {path.relative_to(app)} ({archs})")
        if not versions or any(version_tuple(v) > version_tuple(target) for v in versions):
            raise PackageError(f"最低系统版本不兼容: {path.relative_to(app)} ({versions})")
        if install_id and install_id.startswith("/") and not install_id.startswith(SYSTEM_PREFIXES):
            raise PackageError(f"包外 dylib ID: {path.relative_to(app)} -> {install_id}")
        for rpath in rpaths:
            if not inside(expand_path(rpath, path, executable), app):
                raise PackageError(f"包外 rpath: {path.relative_to(app)} -> {rpath}")
        for dependency in dependencies:
            if dependency.startswith(SYSTEM_PREFIXES):
                continue  # System libraries may reside only in the dyld shared cache.
            if dependency.startswith("@rpath/"):
                suffix = dependency[len("@rpath/"):]
                candidates = []
                for owner, paths in ((path, rpaths), (executable, main_rpaths)):
                    for rpath in paths:
                        base = expand_path(rpath, owner, executable)
                        if base is not None:
                            candidates.append(base / suffix)
            else:
                candidate = expand_path(dependency, path, executable)
                candidates = [candidate] if candidate is not None else []
            if not any(inside(candidate, app) and candidate.is_file() for candidate in candidates):
                raise PackageError(f"缺失或位于包外的依赖: {path.relative_to(app)} -> {dependency}")
    print(f"运行时依赖校验通过：{len(files)} 个 Mach-O，架构 {architecture}，macOS {target}")


def sign_app(app):
    _, executable = load_info(app)
    for path in macho_files(app):
        if path != executable:
            checked_run(["codesign", "--force", "--sign", "-", path])
    for framework in sorted((app / "Contents/Frameworks").glob("*.framework")):
        checked_run(["codesign", "--force", "--sign", "-", framework])
    checked_run(["codesign", "--force", "--sign", "-", app])
    for attempt in range(6):
        result = checked_run(["codesign", "-dv", app])
        if "Info.plist entries=" in result.stdout + result.stderr:
            break
        if attempt == 5:
            raise PackageError("Info.plist 未绑定进签名")
        time.sleep(0.5)
    checked_run(["codesign", "--verify", "--deep", "--strict", app])


def finish_app(app, output, architecture, target, result_file, log_file):
    validate_app(app, architecture, target)
    sign_app(app)
    info, _ = load_info(app)
    version = str(info.get("CFBundleShortVersionString", "unknown"))
    version = re.sub(r"[^a-zA-Z0-9_.-]", "_", version)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S")
    destination = output / f"CubeShell-{version}-{architecture}-macos{target}-{stamp}-{secrets.token_hex(3)}"
    destination.mkdir()  # Unique name: never overwrite an existing application.
    published = destination / app.name
    app.rename(published)
    checked_run(["codesign", "--verify", "--deep", "--strict", published])
    if log_file is not None:
        shutil.copyfile(log_file, destination / "macdeployqt.log")

    latest = output / "latest"
    if latest.exists() and not latest.is_symlink():
        raise PackageError(f"拒绝覆盖非符号链接的 latest 路径；新包保留在 {published}")
    result_file.write_text(json.dumps({"app": str(published), "version": version}, ensure_ascii=False))
    temporary_link = output / f".latest-{secrets.token_hex(6)}"
    temporary_link.symlink_to(destination.name, target_is_directory=True)
    try:
        os.replace(temporary_link, latest)
    finally:
        if temporary_link.is_symlink():
            temporary_link.unlink()
    print(f"已发布全新应用包：{published}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    prepare = commands.add_parser("prepare")
    prepare.add_argument("source", type=Path)
    prepare.add_argument("app", type=Path)
    normalize = commands.add_parser("normalize")
    normalize.add_argument("app", type=Path)
    normalize.add_argument("--bundler", type=Path, required=True)
    for name in ("validate", "finish"):
        command = commands.add_parser(name)
        command.add_argument("app", type=Path)
        command.add_argument("--arch", required=True)
        command.add_argument("--target", required=True)
        if name == "finish":
            command.add_argument("--output", type=Path, required=True)
            command.add_argument("--result", type=Path, required=True)
            command.add_argument("--log", type=Path)
    args = parser.parse_args()
    try:
        if args.command == "prepare":
            prepare_app(args.source, args.app)
        elif args.command == "normalize":
            normalize_app(args.app.resolve(), args.bundler)
        elif args.command == "validate":
            validate_app(args.app, args.arch, args.target)
        else:
            finish_app(args.app.resolve(), args.output.resolve(), args.arch, args.target, args.result, args.log)
    except (PackageError, OSError, ValueError, ExpatError) as error:
        print(f"本机打包失败：{error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
