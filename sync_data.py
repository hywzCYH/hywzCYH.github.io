#!/usr/bin/env python3
"""
sync_data.py — 把 GitHub Actions 状态和 artifact 中的 txt 同步到仓库 data/。
在 GitHub Actions 中运行（用内置 GITHUB_TOKEN），也可本地运行（用 PAT）。
"""

import io, json, os, sys, zipfile
from datetime import datetime, timezone
from pathlib import Path
import requests

GH_TOKEN = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN", "")
REPO = os.environ.get("REPO") or os.environ.get("GITHUB_REPOSITORY", "")
WORKFLOW_NAME = os.environ.get("WORKFLOW_NAME", "DOA name scan")
MAX_RUNS = int(os.environ.get("MAX_RUNS", "10"))
DATA_DIR = Path(os.environ.get("DATA_DIR", "data"))
TXT_DIR = DATA_DIR / "txt"
INDEX_FILE = DATA_DIR / "index.json"

if not REPO or "/" not in REPO:
    sys.exit("[ERROR] 需要 REPO=owner/repo")
if not GH_TOKEN:
    sys.exit("[ERROR] 需要 GH_TOKEN 或 GITHUB_TOKEN")

OWNER, NAME = REPO.split("/", 1)
API = "https://api.github.com"
HEADERS = {
    "Accept": "application/vnd.github+json",
    "Authorization": f"Bearer {GH_TOKEN}",
    "X-GitHub-Api-Version": "2022-11-28",
}


def gh(path, params=None):
    r = requests.get(f"{API}{path}", headers=HEADERS, params=params or {}, timeout=30)
    if r.status_code == 404:
        return None
    r.raise_for_status()
    return r.json()


def find_workflow():
    data = gh(f"/repos/{OWNER}/{NAME}/actions/workflows") or {}
    for wf in data.get("workflows", []):
        if WORKFLOW_NAME.lower() in (wf.get("name") or "").lower():
            return wf
    return None


def safe(s):
    return "".join(c if c.isalnum() or c in "-_." else "_" for c in s)[:80]


def extract_txt(zip_bytes):
    out = []
    with zipfile.ZipFile(io.BytesIO(zip_bytes)) as zf:
        for name in zf.namelist():
            if name.endswith("/") or not name.lower().endswith(".txt"):
                continue
            try:
                out.append((name, zf.read(name).decode("utf-8", errors="replace")))
            except Exception:
                pass
    return out


def main():
    DATA_DIR.mkdir(parents=True, exist_ok=True)
    TXT_DIR.mkdir(parents=True, exist_ok=True)

    wf = find_workflow()
    if not wf:
        sys.exit(f"[ERROR] 未找到名称含 '{WORKFLOW_NAME}' 的 workflow")
    print(f"[INFO] workflow: {wf['name']} ({wf['path']})")

    # 读取已同步记录，避免重复下载
    synced = {}
    if INDEX_FILE.exists():
        try:
            synced = json.loads(INDEX_FILE.read_text("utf-8")).get("synced_artifacts", {})
        except Exception:
            pass

    runs_data = gh(
        f"/repos/{OWNER}/{NAME}/actions/workflows/{wf['id']}/runs",
        {"per_page": MAX_RUNS},
    ) or {}
    runs_out = []

    for run in runs_data.get("workflow_runs", []):
        run_info = {
            "id": run["id"],
            "number": run.get("run_number"),
            "status": run.get("status"),
            "conclusion": run.get("conclusion"),
            "branch": run.get("head_branch"),
            "created_at": run.get("created_at"),
            "html_url": run.get("html_url"),
            "title": run.get("display_title") or run.get("name"),
            "artifacts": [],
        }

        arts = gh(f"/repos/{OWNER}/{NAME}/actions/runs/{run['id']}/artifacts",
                  {"per_page": 100}) or {}
        for art in arts.get("artifacts", []):
            art_info = {
                "id": art["id"],
                "name": art.get("name"),
                "size": art.get("size_in_bytes"),
                "expired": art.get("expired", False),
                "txt_files": [],
            }
            aid = str(art["id"])

            if aid in synced and not art.get("expired"):
                art_info["txt_files"] = synced[aid]["txt_files"]
                run_info["artifacts"].append(art_info)
                continue
            if art.get("expired"):
                run_info["artifacts"].append(art_info)
                continue

            try:
                print(f"[INFO] 下载 artifact: {art['name']} (run #{run.get('run_number')})")
                r = requests.get(
                    f"{API}/repos/{OWNER}/{NAME}/actions/artifacts/{art['id']}/zip",
                    headers=HEADERS, allow_redirects=True, timeout=120,
                )
                r.raise_for_status()
                txts = extract_txt(r.content)
            except Exception as e:
                print(f"[WARN] 下载失败 {art['name']}: {e}")
                run_info["artifacts"].append(art_info)
                continue

            saved = []
            for fname, content in txts:
                out_name = (
                    f"run{run.get('run_number', run['id'])}-"
                    f"{safe(art['name'] or 'artifact')}-"
                    f"{safe(Path(fname).name)}"
                )
                (TXT_DIR / out_name).write_text(content, encoding="utf-8")
                saved.append(f"data/txt/{out_name}")
                print(f"[OK] {out_name}")
            art_info["txt_files"] = saved
            synced[aid] = {"txt_files": saved}
            run_info["artifacts"].append(art_info)

        runs_out.append(run_info)

    index = {
        "generated_at": datetime.now(timezone.utc).isoformat(),
        "repo": f"{OWNER}/{NAME}",
        "workflow": {"id": wf["id"], "name": wf["name"], "path": wf["path"]},
        "runs": runs_out,
        "synced_artifacts": synced,
    }
    INDEX_FILE.write_text(json.dumps(index, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"[OK] 写入 {INDEX_FILE}，共 {len(runs_out)} runs")


if __name__ == "__main__":
    main()
