# Copyright (c) 2026 Mikhail Grushinskiy
"""Acquire Dutch source archives for local study. Never publish these files."""
import datetime
import hashlib
import json
import pathlib
import shutil
import sys
import tempfile
import urllib.request
import zipfile

HOST = "https://www.vaarweginformatie.nl"


def read(path):
    with urllib.request.urlopen(HOST + path, timeout=60) as response:
        return json.load(response)


def acquire(output):
    path = read("/frp/api/settings")["fddDownloadPath"]
    rows = read("/frp/api/webcontent/downloads?pageId=infra/enc")
    for area in ("waddenzee", "zeeland"):
        row, = [r for r in rows if r["name"].lower().startswith(area+" met diepte")]
        url = HOST + "/fdd/" + path + str(int(row["fileId"]))
        with tempfile.TemporaryDirectory(dir=output) as tmp:
            archive = pathlib.Path(tmp) / "source.zip"
            with urllib.request.urlopen(url, timeout=180) as response, archive.open("wb") as stream:
                shutil.copyfileobj(response, stream)
            with zipfile.ZipFile(archive) as z:
                if sum(i.file_size for i in z.infolist()) > 1024**3 or z.testzip():
                    raise ValueError("invalid archive")
                if not any(n.upper().endswith(".000") for n in z.namelist()):
                    raise ValueError("missing base cells")
            with archive.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").hexdigest()
            record = dict(dataset=row, url=url, area=area, sha256=digest, bytes=archive.stat().st_size,
                          acquired=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                          license=None, redistribution=None, modification=None, surveyDate=None,
                          restrictions="Local evaluation only pending rights review")
            archive.replace(output / (digest+".zip"))
            manifest = pathlib.Path(tmp) / "source.json"
            manifest.write_text(json.dumps(record, indent=2), encoding="utf-8")
            manifest.replace(output / (digest+".json"))


if __name__ == "__main__":
    root = pathlib.Path(sys.argv[1])
    root.mkdir(parents=True, exist_ok=True)
    acquire(root)
