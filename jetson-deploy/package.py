"""按清单创建 Jetson 采集端和可选 Expo Go 源码包，不复制设备缓存或用户数据。"""
from pathlib import Path
import hashlib
import re
import tarfile
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
APP = ROOT / "build/expo-app"


def copy(src, dst):
    dst.parent.mkdir(parents=True, exist_ok=True)
    if src.is_symlink():
        raise RuntimeError(f"不打包链接 {src}")
    dst.write_bytes(src.read_bytes())
    dst.chmod(0o755 if src.suffix == ".sh" else 0o644)


def runtime(dest):
    for name in ("collect_dataset", "dataset_sync", "control", "usb_link", "wheel_velocity",
                 "test_dataset", "test_wheel_velocity", "test_usb"):
        copy(ROOT/f"phone/{name}.py", dest/f"phone/{name}.py")
    for name in ("dataset_gateway", "test_dataset_gateway"):
        copy(ROOT/f"expo-debug/{name}.py", dest/f"expo-debug/{name}.py")
    for name in ("gateway","auth","commands","diagnostics","discovery","images","phone_bridge","streaming"):
        copy(APP/f"gateway/{name}.py", dest/f"gateway/{name}.py")
    # 移除仅在旧电脑上有效的启动示例，不迁移执行历史或脚本路径。
    commands = dest/"gateway/commands.py"
    s = commands.read_text()
    a = s.index("        # 新安装提供两个示例")
    b = s.index("        self.approved:", a)
    commands.write_text(s[:a]+"        self.defaults: List[Dict[str, Any]] = []\n"+s[b:])
    deps = (APP/"gateway/requirements.txt").read_text()
    (dest/"requirements.txt").write_text(deps.rstrip()+"\npyserial==3.5\n")
    for filename in ("start.sh","README.md"):
        copy(HERE/filename, dest/filename)


def mobile(dest):
    for name in ("app.json", "package.json", "package-lock.json", "tsconfig.json",
                 "BufferedImage.tsx","TerminalWindow.tsx","connectionStatus.ts","frameBuffer.ts","latency.ts"):
        copy(APP/name, dest/name)
    for folder in ("app","modules","assets","providers","services","ui"):
        for src in (APP/folder).rglob("*"):
            if src.is_file() and src.suffix in {".ts",".tsx",".json",".png"} and not src.name.startswith("."):
                copy(src,dest/src.relative_to(APP))
    config = dest/"services/amap-credentials.ts"
    text, count = re.subn(r"^const (DEFAULT_WEB_KEY|DEFAULT_SECURITY_CODE) = .*?;$", r"const \1 = '';", config.read_text(), flags=re.M)
    assert count == 2
    config.write_text(text.replace("默认随 App 分发，首次安装无需手动填写高德 Web JS API 凭据。","迁移包不包含地图凭据。"))
    provider = dest/"providers/command-provider.tsx"
    provider.write_text(re.sub(r"export const fallbackDefaults: DefaultOption\[\] = \[.*?\n\];",
                               "export const fallbackDefaults: DefaultOption[] = [];",provider.read_text(),flags=re.S))
    copy(HERE/"EXPO.md", dest/"README.md")
    copy(HERE/"metro.sh", dest/"metro.sh")


if __name__ == "__main__":
    if (APP/"app/(tabs)/monitor/dataset.tsx").read_bytes() != (ROOT/"expo-debug/dataset.tsx").read_bytes():
        raise SystemExit("请先运行 bash expo-debug/prepare.sh 更新调试副本")
    with tempfile.TemporaryDirectory() as tmp:
        manifest = []
        for name, build in (("jetson-car",runtime), ("expo-go-client",mobile)):
            folder = Path(tmp)/name
            build(folder)
            package = HERE/(name+".tar.gz")
            with tarfile.open(package,"w:gz") as archive:
                for path in sorted(folder.rglob("*")):
                    if path.is_file():
                        assert b"/home/lee/" not in path.read_bytes(), path
                        archive.add(path,arcname=str(path.relative_to(tmp)))
            manifest.append(hashlib.sha256(package.read_bytes()).hexdigest()+"  "+package.name)
            print(package.name,package.stat().st_size)
        (HERE/"SHA256SUMS").write_text("\n".join(manifest)+"\n")
