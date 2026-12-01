"""Announces a published Sol release in Discord (.github/workflows/discord-release.yml).

Posts one embed through the webhook in DISCORD_WEBHOOK_URL: the release name
linking to the release on GitHub, and the release notes. The notes are the
release body as written on GitHub, with HTML comments removed, Markdown's
hard-wrapped lines joined (Discord shows every newline) and every heading as a
Discord "##" heading.

  python scripts/discord_release.py <release.json>   # a GitHub release object
  python scripts/discord_release.py <release.json> --dry-run   # print the payload only
"""
import json
import os
import re
import sys
import time
import urllib.error
import urllib.request

DESCRIPTION_LIMIT = 4096  # Discord's embed description limit.
COLOR = 0x4F545C  # Dark grey (user, 2026-12-01).


def clean_notes(body: str) -> str:
    """Release Markdown as Discord shows it: no comments, wrapped lines joined, "##" headings."""
    text = re.sub(r"<!--.*?-->", "", body.replace("\r\n", "\n"), flags=re.S)
    lines: list[str] = []
    for raw in text.split("\n"):
        line = raw.rstrip()
        starts_block = (not line or line.lstrip().startswith(("- ", "* ", "#", ">", "|", "```"))
                        or re.match(r"\s*\d+\.\s", line))
        if lines and lines[-1] and not starts_block and not lines[-1].lstrip().startswith(("#", "```")):
            lines[-1] += " " + line.strip()
        else:
            lines.append(line)
    text = "\n".join(lines)
    text = re.sub(r"(?m)^#{1,6}\s+", "## ", text)
    return re.sub(r"\n{3,}", "\n\n", text).strip()


def payload(release: dict) -> dict:
    url = release["html_url"]
    notes = clean_notes(release.get("body") or "")
    more = f"\n\n[Full notes on GitHub]({url})"
    if len(notes) > DESCRIPTION_LIMIT:
        notes = notes[:DESCRIPTION_LIMIT - len(more) - 1].rstrip() + "…" + more
    embed = {"title": release.get("name") or release["tag_name"], "url": url, "color": COLOR,
             "description": notes or f"[Release notes on GitHub]({url})"}
    if release.get("published_at"):
        embed["timestamp"] = release["published_at"]
    return {"username": "Sol", "embeds": [embed], "allowed_mentions": {"parse": []}}


def post(webhook: str, body: dict) -> None:
    data = json.dumps(body).encode()
    for attempt in range(3):
        request = urllib.request.Request(webhook, data=data, method="POST", headers={
            "Content-Type": "application/json", "User-Agent": "SolReleaseAnnouncer (https://github.com/sol-browser/sol, 1)"})
        try:
            with urllib.request.urlopen(request, timeout=30) as response:
                if response.status in (200, 204):
                    return
        except urllib.error.HTTPError as error:
            if error.code == 429 and attempt < 2:
                time.sleep(float(json.loads(error.read() or b"{}").get("retry_after", 2)) + 0.5)
                continue
            raise SystemExit(f"Discord rejected the announcement: HTTP {error.code}")
    raise SystemExit("Discord did not accept the announcement")


def main() -> None:
    release = json.loads(open(sys.argv[1], encoding="utf-8").read())
    body = payload(release)
    if "--dry-run" in sys.argv:
        print(json.dumps(body, indent=2, ensure_ascii=False))
        return
    webhook = os.environ.get("DISCORD_WEBHOOK_URL", "")
    if not webhook:
        print("::notice::DISCORD_WEBHOOK_URL is not set; no announcement sent")
        return
    post(webhook, body)
    print(f"Announced {release['tag_name']} in Discord")


if __name__ == "__main__":
    main()
