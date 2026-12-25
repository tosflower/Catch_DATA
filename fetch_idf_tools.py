"""为 Linux x86_64 上的 ESP32-S3 安装器预取工具，支持跨镜像续传。"""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys


def verified(path, spec):
    if not path.is_file() or path.stat().st_size != spec["size"]:
        return False
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest() == spec["sha256"]


def fetch(spec, folder):
    url = spec["url"]
    dest = folder / url.split("/")[-1]
    if verified(dest, spec):
        return
    part = dest.with_name(dest.name + ".tmp")
    # 优先使用上次能建立连接的 GitHub，再轮换乐鑫镜像。
    urls = [url]
    if url.startswith("https://github.com/"):
        urls += [url.replace("github.com/", host + "/github_assets/", 1)
                 for host in ("dl.espressif.com", "dl.espressif.cn")]
    unsupported = set()
    for source in urls * 2:
        size = part.stat().st_size if part.exists() else 0
        if size >= spec["size"]:
            if verified(part, spec):
                part.replace(dest)
                return
            print("缓存校验失败，重新下载", dest.name, flush=True)
            part.unlink()
            size = 0
        if source in unsupported:
            # 若服务器只支持整包下载，使用另一文件，避免覆盖原断点。
            fresh = dest.with_name(dest.name + ".fresh")
            result = subprocess.run([
                "curl", "--fail", "--location", "--proto", "=https", "--progress-bar",
                "--connect-timeout", "15", "--speed-limit", "1024", "--speed-time", "45",
                "--output", str(fresh), source])
            if verified(fresh, spec):
                fresh.replace(dest)
                part.unlink(missing_ok=True)
                return
            continue
        print(f"{size}/{spec['size']} 字节，下载 {source}", flush=True)
        result = subprocess.run([
            "curl", "--fail", "--location", "--proto", "=https", "--progress-bar",
            "--connect-timeout", "15", "--speed-limit", "1024", "--speed-time", "45",
            "--continue-at", "-", "--output", str(part), source])
        if verified(part, spec):
            part.replace(dest)
            print("SHA-256 校验通过", dest.name, flush=True)
            return
        if result.returncode == 33 and size:
            # 该站不支持 Range，先保留原进度，换站续传。
            unsupported.add(source)
            print("该站不支持续传，切换来源。", flush=True)
    raise SystemExit(f"下载未完成，已保留 {part}。连接恢复后重跑脚本。")


def main():
    tools = json.loads(Path(sys.argv[1]).read_text())["tools"]
    root = Path(os.environ.get("IDF_TOOLS_PATH", "~/.espressif")).expanduser()
    folder = root / "dist"
    folder.mkdir(parents=True, exist_ok=True)
    for tool in tools:
        targets = tool.get("supported_targets", ["all"])
        if tool["install"] != "always" or not {"esp32s3", "all"}.intersection(targets):
            continue
        version = next(v for v in tool["versions"] if v["status"] == "recommended")
        if (root / "tools" / tool["name"] / version["name"]).is_dir():
            continue
        fetch(version.get("linux-amd64") or version["any"], folder)


if __name__ == "__main__":
    main()
