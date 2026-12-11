"""Generate build notes from commits since the last successful branch build."""
import json
import os
from pathlib import Path
import subprocess
import urllib.parse
import urllib.request


def git(*args):
    return subprocess.check_output(["git", *args], text=True).strip()


def previous_build():
    repository = os.environ["GITHUB_REPOSITORY"]
    branch = os.environ["GITHUB_REF_NAME"]
    current = git("rev-parse", "HEAD")
    api = os.environ.get("GITHUB_API_URL", "https://api.github.com")
    for page in range(1, 6):
        query = urllib.parse.urlencode({
            "branch": branch, "status": "success", "per_page": 100, "page": page,
        })
        request = urllib.request.Request(
            f"{api}/repos/{repository}/actions/workflows/build.yml/runs?{query}",
            headers={"Authorization": f"Bearer {os.environ['GH_TOKEN']}",
                     "Accept": "application/vnd.github+json"},
        )
        with urllib.request.urlopen(request, timeout=20) as response:
            runs = json.load(response)["workflow_runs"]
        for run in runs:
            sha = run["head_sha"]
            if sha != current and subprocess.run(
                ["git", "merge-base", "--is-ancestor", sha, current],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            ).returncode == 0:
                return sha
        if len(runs) < 100:
            break
    return ""


def main():
    try:
        base = previous_build()
    except (OSError, ValueError, KeyError):
        print("Previous build lookup unavailable; using the latest reachable tag.")
        base = ""
    if not base:
        try:
            base = git("describe", "--tags", "--abbrev=0", "HEAD^")
        except subprocess.CalledProcessError:
            base = ""
    commits = []
    for line in git("log", "--format=%h%x00%s", f"{base}..HEAD" if base else "HEAD").splitlines():
        sha, subject = line.split("\0", 1)
        commits.append({"sha": sha, "subject": subject})
    notes = {"base": base, "sha": git("rev-parse", "HEAD"),
             "branch": os.environ["GITHUB_REF_NAME"], "commits": commits}
    directory = Path("module")
    (directory / "CHANGELOG.json").write_text(json.dumps(notes, ensure_ascii=False) + "\n")
    lines = ["# Build changelog", "", f"Commit: {notes['sha']}",
             f"Branch: {notes['branch']}", f"Baseline: {base or 'initial build'}", ""]
    lines += [f"- {item['sha']} {item['subject']}" for item in commits] or ["- No new commits."]
    (directory / "CHANGELOG.md").write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
