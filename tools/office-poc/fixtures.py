# /// script
# dependencies = ["python-docx==1.2.0", "openpyxl==3.1.5", "python-pptx==1.0.2"]
# ///
"""Create independent, synthetic OOXML inputs with a known fill on the first screen."""
from pathlib import Path
import sys

from docx import Document
from docx.oxml import OxmlElement
from docx.oxml.ns import qn
from openpyxl import Workbook
from openpyxl.styles import PatternFill
from pptx import Presentation
from pptx.dml.color import RGBColor
from pptx.enum.shapes import MSO_SHAPE
from pptx.util import Inches

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
scale = int(sys.argv[2]) if len(sys.argv) > 2 else 1
if scale < 1:
    raise ValueError("scale must be positive")
color = "27B67A"
label = "서울 Office 123"
doc = Document()
doc.add_paragraph(label)
cell = doc.add_table(rows=1, cols=1).cell(0, 0)
shade = OxmlElement("w:shd")
shade.set(qn("w:fill"), color)
cell._tc.get_or_add_tcPr().append(shade)
cell.text = "검증 표"
for i in range(120 * scale):
    doc.add_paragraph(f"{i} 문단 - Rendering sample.")
doc.save(out / "sample.docx")

book = Workbook()
sheet = book.active
sheet.column_dimensions["A"].width = 28
sheet["A1"] = label
sheet["A1"].fill = PatternFill("solid", fgColor="FF" + color)
for i in range(2, 2 + 2000 * scale):
    sheet.append([i, i * 3, f"=A{i}+B{i}"])
book.save(out / "sample.xlsx")

deck = Presentation()
for i in range(12 * scale):
    slide = deck.slides.add_slide(deck.slide_layouts[6])
    shape = slide.shapes.add_shape(MSO_SHAPE.RECTANGLE, Inches(1), Inches(1), Inches(4), Inches(1))
    shape.fill.solid()
    shape.fill.fore_color.rgb = RGBColor.from_string(color)
    shape.text = f"{label} {i}"
deck.save(out / "sample.pptx")
