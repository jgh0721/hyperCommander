# /// script
# dependencies = ["python-docx==1.2.0", "openpyxl==3.1.5", "python-pptx==1.0.2"]
# ///
"""Independently reopen each exported document and compare package members."""
import json
import sys
from pathlib import Path
from zipfile import ZipFile

from docx import Document
from openpyxl import load_workbook
from pptx import Presentation

inputs, results = map(Path, sys.argv[1:])
rows = json.loads((results / "samples.json").read_text())
checks = []
for row in rows:
    if row["engine"] != "office-engine":
        continue
    fmt = row["format"]
    original = inputs / ("sample." + fmt)
    saved = results / f"saved-{row['run']}.{fmt}"
    check = {"run": row["run"], "format": fmt, "pass": False}
    try:
        if row.get("error") or "saveMs" not in row:
            raise ValueError(row.get("error", "No completed export"))
        with ZipFile(original) as before, ZipFile(saved) as after:
            check["lostParts"] = sorted(set(before.namelist()) - set(after.namelist()))
            check["changedParts"] = sorted(p for p in before.namelist()
                                           if p in after.namelist() and before.read(p) != after.read(p))
            if after.testzip() is not None:
                raise ValueError("Invalid ZIP member CRC")
        if fmt == "docx":
            a, b = Document(original), Document(saved)
            paragraphs = [p.text for p in b.paragraphs]
            check["edit"] = sum(p.count("HC-EDIT") for p in paragraphs) == 1
            check["otherContent"] = ([p.replace("HC-EDIT", "") for p in paragraphs] == [p.text for p in a.paragraphs]
                                     and b.tables[0].cell(0, 0).text == a.tables[0].cell(0, 0).text)
        elif fmt == "xlsx":
            a, b = load_workbook(original).active, load_workbook(saved).active
            check["edit"] = b["B1"].value == "HC-EDIT"
            check["otherContent"] = (a.max_row == b.max_row and a.max_column == b.max_column
                                     and a["A1"].fill.fgColor.rgb == b["A1"].fill.fgColor.rgb
                                     and all(c.value == b[c.coordinate].value for row_cells in a.rows
                                             for c in row_cells if c.coordinate != "B1"))
        else:
            a, b = Presentation(original), Presentation(saved)
            check["edit"] = str(b.slides[0].shapes[0].fill.fore_color.rgb) == "CC4433"
            check["otherContent"] = (len(a.slides) == len(b.slides)
                                     and all(x.shapes[0].text == y.shapes[0].text
                                             for x, y in zip(a.slides, b.slides)))
        check["pass"] = check["edit"] and check["otherContent"] and not check["lostParts"]
    except Exception as e:
        check["error"] = repr(e)
    checks.append(check)
print(json.dumps(checks, indent=2))
sys.exit(0 if checks and all(row["pass"] for row in checks) else 1)
