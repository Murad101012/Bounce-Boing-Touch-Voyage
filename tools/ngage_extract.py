#!/usr/bin/env python3
"""Extract parts from an N-Gage .ngage (multipart MIME) game package."""
import email
import email.policy
import hashlib
import os
import sys

src = sys.argv[1]
outdir = sys.argv[2]
os.makedirs(outdir, exist_ok=True)

with open(src, "rb") as fh:
    raw = fh.read()

msg = email.message_from_bytes(raw, policy=email.policy.compat32)
print("top-level content-type:", msg.get("Content-Type"))

extracted = []
for i, part in enumerate(msg.walk()):
    if part.get_content_maintype() == "multipart":
        continue
    ctype = part.get("Content-Type", "")
    cid = (part.get("Content-ID") or "").strip("<>")
    payload = part.get_payload(decode=True)
    if payload is None:
        payload = b""
    ext = ".sis" if "sis" in ctype else (".xml" if "xml" in ctype else ".bin")
    name = f"part{i}_{cid or 'unknown'}"
    path = os.path.join(outdir, name + ext)
    with open(path, "wb") as out:
        out.write(payload)
    extracted.append((name, ctype, len(payload), hashlib.sha256(payload).hexdigest(), path))

for name, ctype, size, digest, path in extracted:
    print(f"{name}\n  type={ctype}\n  size={size}\n  sha256={digest}\n  -> {path}")
