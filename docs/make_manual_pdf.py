#!/usr/bin/env python3
"""Turns docs/ShedLiveManual.md (plain text with section underlines) into a PDF. Needs reportlab."""
import re, sys
from reportlab.lib.pagesizes import letter
from reportlab.lib.styles import ParagraphStyle
from reportlab.platypus import SimpleDocTemplate, Paragraph, Preformatted, Spacer
from reportlab.lib.units import inch
from xml.sax.saxutils import escape

src, dst, version = sys.argv[1], sys.argv[2], (sys.argv[3] if len(sys.argv) > 3 else "")
lines = open(src, encoding="utf-8").read().splitlines()
h1 = ParagraphStyle("h1", fontName="Helvetica-Bold", fontSize=22, spaceAfter=10)
h2 = ParagraphStyle("h2", fontName="Helvetica-Bold", fontSize=14, spaceBefore=16, spaceAfter=6, textColor="#c4560a")
body = ParagraphStyle("b", fontName="Helvetica", fontSize=10, leading=14, spaceAfter=6)
mono = ParagraphStyle("m", fontName="Courier", fontSize=8.5, leading=11)

story = [Paragraph("Shed + Shed Live" + (f" {version}" if version else ""), h1)]
block, i = [], 0
def flush():
    global block
    if block:
        story.append(Preformatted("\n".join(block).rstrip(), mono))
        block = []
while i < len(lines):
    ln = lines[i]
    nxt = lines[i + 1] if i + 1 < len(lines) else ""
    if ln.strip() and re.fullmatch(r"-{3,}|={3,}", nxt.strip() or "x"):
        flush(); story.append(Paragraph(escape(ln.strip()), h2)); i += 2; continue
    block.append(ln); i += 1
flush()
SimpleDocTemplate(dst, pagesize=letter, leftMargin=0.7*inch, rightMargin=0.7*inch,
                  topMargin=0.7*inch, bottomMargin=0.7*inch, title="Shed Live manual").build(story)
