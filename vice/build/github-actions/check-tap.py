import base64
import json
import os
import re
import sys
import time
from urllib.parse import quote
from urllib.request import Request, urlopen


def api(path):
    request = Request(f"https://api.github.com/repos/muhmi/{path}", headers={
        "Accept": "application/vnd.github+json",
        "Authorization": f"Bearer {os.environ['GITHUB_TOKEN']}",
        "Cache-Control": "no-cache",
    })
    with urlopen(request, timeout=30) as response:
        return json.load(response)


def tap_formula():
    content = api("homebrew-vice-gsync/contents/Formula/vice-gsync.rb?ref=main")
    return base64.b64decode(content["content"]).decode()


def matches(formula, release):
    if release["draft"]:
        return False
    asset, = [asset for asset in release["assets"] if re.fullmatch(
        r"vice-gsync-[\w.-]+-macos-arm64-[0-9a-f]+\.tar\.gz", asset["name"])]
    expected = {"url": asset["browser_download_url"],
                "version": release["tag_name"].removeprefix("v"),
                "sha256": asset["digest"].removeprefix("sha256:")}
    return all(re.findall(rf'^  {field} "([^"]+)"$', formula, re.M) == [value]
               for field, value in expected.items())


def main():
    tag = sys.argv[1] if len(sys.argv) > 1 else re.search(
        r"/releases/download/([^/]+)/", tap_formula())[1]
    release = api(f"vice-gsync/releases/tags/{quote(tag, safe='')}")
    deadline = time.monotonic() + 20 * 60
    while True:
        if matches(tap_formula(), release):
            print(f"Tap main matches {tag}: version, URL and asset SHA256")
            return
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise SystemExit(f"Tap main is stale for {tag} after 20 minutes; inspect tap Update formula runs")
        print(f"Waiting for tap main to match {tag}", flush=True)
        time.sleep(min(30, remaining))


if __name__ == "__main__":
    main()
