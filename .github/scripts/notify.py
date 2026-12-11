"""Send CI status, GitHub release/artifact link and generated notes to Telegram."""
import json
import os
from pathlib import Path
import urllib.parse
import urllib.request


def message(env, notes):
    status = env["STATUS"]
    lines = ["VoidZMount CI", "", f"Status: {status}",
             f"Branch: {env['BRANCH'][:100]}", f"Commit: {env['SHA'][:7]}",
             f"Build: {env['RUN_URL']}"]
    if status == "SUCCESS":
        release = env.get("RELEASE_URL")
        if release:
            lines += [f"Release: {env.get('RELEASE_TAG', '')[:100]}",
                      f"Download: {release}", "", "Changelog:"]
        else:
            lines += [f"Artifact: {env.get('ARTIFACT', '')[:200]}",
                      f"Download: {env.get('ARTIFACT_URL') or env['RUN_URL']}",
                      "", "Changelog:"]
        commits = notes.get("commits", [])
        if not commits:
            lines.append("No new commits.")
        for index, item in enumerate(commits):
            entry = f"- {item['sha'][:7]} {' '.join(item['subject'].split())[:180]}"
            # Stay below Telegram's 4096 UTF-16-unit limit, including emoji.
            candidate = "\n".join(lines + [entry])
            if len(candidate.encode("utf-16-le")) // 2 > 3400:
                lines.append(f"… {len(commits) - index} more; full changelog inside ZIP.")
                break
            lines.append(entry)
    return "\n".join(lines)


def main():
    token = os.environ.get("TELEGRAM_BOT_TOKEN")
    chat = os.environ.get("TELEGRAM_CHAT_ID")
    if not token or not chat:
        return
    path = Path(os.environ["RUNNER_TEMP"]) / "CHANGELOG.json"
    notes = json.loads(path.read_text()) if path.exists() else {}
    data = urllib.parse.urlencode({
        "chat_id": chat, "text": message(os.environ, notes),
        "disable_web_page_preview": "true",
    }).encode()
    request = urllib.request.Request(f"https://api.telegram.org/bot{token}/sendMessage", data=data)
    try:
        with urllib.request.urlopen(request, timeout=20) as response:
            if not json.load(response).get("ok"):
                raise ValueError("Telegram rejected the notification")
    except (OSError, ValueError):
        # Do not print exception URLs: Telegram embeds the secret in the URL.
        print("::warning::Telegram notification failed; check bot/chat configuration.")


if __name__ == "__main__":
    main()
