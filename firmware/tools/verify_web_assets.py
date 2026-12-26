#!/usr/bin/env python3
"""Build and validate a deterministic manifest of the embedded AxeOS distribution."""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
from html.parser import HTMLParser
from urllib.parse import urlparse

class References(HTMLParser):
    def __init__(self):
        super().__init__()
        self.refs = []
    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        candidate = attrs.get("src") if tag == "script" else attrs.get("href") if tag == "link" else None
        if candidate:
            self.refs.append(candidate)

def require(condition, detail):
    if not condition:
        raise ValueError(detail)

def inventory(root, image=None):
    files = {}
    payloads = {}
    for path in sorted(root.rglob("*")):
        require(not path.is_symlink(), f"Symlink in web assets: {path}")
        if not path.is_file():
            continue
        rel = path.relative_to(root).as_posix()
        compressed = path.suffix == ".gz"
        url = "/" + (rel[:-3] if compressed else rel)
        require(url not in files, f"Duplicate embedded URL: {url}")
        payload = path.read_bytes()
        require(bool(payload), f"Empty web asset: {rel}")
        decoded = gzip.decompress(payload) if compressed else payload
        files[url] = {"file": rel, "gzip": compressed, "size": len(payload),
                      "sha256": hashlib.sha256(payload).hexdigest(),
                      "decoded_sha256": hashlib.sha256(decoded).hexdigest()}
        payloads[url] = decoded
        if image is not None:
            require(payload in image, f"Exact shipped asset absent from firmware: {rel}")
    require(files.get("/index.html", {}).get("gzip"), "Missing compressed index.html")
    html = References()
    html.feed(payloads["/index.html"].decode("utf-8"))
    local_refs = []
    for ref in html.refs:
        parsed = urlparse(ref)
        if parsed.scheme or parsed.netloc or not parsed.path or ref.startswith("#"):
            continue
        url = "/" + parsed.path.lstrip("/")
        require(url in files, f"Missing index reference: {url}")
        local_refs.append(url)
    require(any(url.endswith(".js") for url in local_refs), "Index references no scripts")
    require(any(url.endswith(".css") for url in local_refs), "Index references no styles")
    return {"format": 1, "files": dict(sorted(files.items())), "index_refs": sorted(local_refs)}

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dist", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--image", type=Path)
    parser.add_argument("--verify-existing", action="store_true")
    args = parser.parse_args()
    result = inventory(args.dist, args.image.read_bytes() if args.image else None)
    if args.verify_existing:
        require(result == json.loads(args.manifest.read_text()), "Web assets changed after manifest creation")
    else:
        args.manifest.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
    print(f"Verified {len(result['files'])} assets and {len(result['index_refs'])} index references" +
          (" embedded in image" if args.image else ""))

if __name__ == "__main__":
    main()
