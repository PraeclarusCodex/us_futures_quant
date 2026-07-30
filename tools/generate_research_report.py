#!/usr/bin/env python3
"""Generate the Turkish USFQ research evidence report."""

from __future__ import annotations

from pathlib import Path
from typing import Iterable

from reportlab.lib.colors import Color, HexColor, white
from reportlab.lib.pagesizes import A4, landscape
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.pdfgen import canvas


ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "output" / "pdf" / "USFQ_Research_Report_TR_2026-07-29.pdf"

PAGE_W, PAGE_H = landscape(A4)
MARGIN = 32

BG = HexColor("#07101F")
PANEL = HexColor("#111D38")
PANEL_2 = HexColor("#0B1730")
LINE = HexColor("#263963")
INK = HexColor("#EAF0FF")
MUTED = HexColor("#91A0C2")
CYAN = HexColor("#58D8FF")
GREEN = HexColor("#63E6A5")
YELLOW = HexColor("#FFD166")
RED = HexColor("#FF6B81")
VIOLET = HexColor("#AA8CFF")

FONT_REGULAR = "/System/Library/Fonts/Supplemental/Arial.ttf"
FONT_BOLD = "/System/Library/Fonts/Supplemental/Arial Bold.ttf"


def setup_fonts() -> None:
    pdfmetrics.registerFont(TTFont("Arial", FONT_REGULAR))
    pdfmetrics.registerFont(TTFont("Arial-Bold", FONT_BOLD))


def rounded_card(
    pdf: canvas.Canvas,
    x: float,
    y: float,
    width: float,
    height: float,
    fill: Color = PANEL,
    stroke: Color = LINE,
    radius: float = 12,
) -> None:
    pdf.setFillColor(fill)
    pdf.setStrokeColor(stroke)
    pdf.setLineWidth(0.8)
    pdf.roundRect(x, y, width, height, radius, fill=1, stroke=1)


def draw_text(
    pdf: canvas.Canvas,
    text: str,
    x: float,
    y: float,
    size: float = 10,
    color: Color = INK,
    bold: bool = False,
) -> None:
    pdf.setFillColor(color)
    pdf.setFont("Arial-Bold" if bold else "Arial", size)
    pdf.drawString(x, y, text)


def draw_right(
    pdf: canvas.Canvas,
    text: str,
    x: float,
    y: float,
    size: float = 10,
    color: Color = INK,
    bold: bool = False,
) -> None:
    pdf.setFillColor(color)
    pdf.setFont("Arial-Bold" if bold else "Arial", size)
    pdf.drawRightString(x, y, text)


def wrap_lines(text: str, width: float, size: float, bold: bool = False) -> list[str]:
    font = "Arial-Bold" if bold else "Arial"
    words = text.split()
    lines: list[str] = []
    current = ""
    for word in words:
        candidate = word if not current else f"{current} {word}"
        if pdfmetrics.stringWidth(candidate, font, size) <= width:
            current = candidate
        else:
            if current:
                lines.append(current)
            current = word
    if current:
        lines.append(current)
    return lines


def paragraph(
    pdf: canvas.Canvas,
    text: str,
    x: float,
    y: float,
    width: float,
    size: float = 9,
    color: Color = MUTED,
    leading: float | None = None,
    bold: bool = False,
) -> float:
    line_height = leading or size * 1.35
    for line in wrap_lines(text, width, size, bold):
        draw_text(pdf, line, x, y, size=size, color=color, bold=bold)
        y -= line_height
    return y


def page_background(pdf: canvas.Canvas, page_number: int, section: str) -> None:
    pdf.setFillColor(BG)
    pdf.rect(0, 0, PAGE_W, PAGE_H, fill=1, stroke=0)
    pdf.setFillColor(Color(0.35, 0.85, 1.0, alpha=0.05))
    for x in range(0, int(PAGE_W) + 1, 40):
        pdf.rect(x, 0, 0.4, PAGE_H, fill=1, stroke=0)
    for y in range(0, int(PAGE_H) + 1, 40):
        pdf.rect(0, y, PAGE_W, 0.4, fill=1, stroke=0)
    draw_text(pdf, "USFQ / RESEARCH-PAPER ONLY", MARGIN, 17, 7.5, MUTED, True)
    draw_right(
        pdf,
        f"{section}  |  {page_number}/5",
        PAGE_W - MARGIN,
        17,
        7.5,
        MUTED,
        True,
    )


def pill(
    pdf: canvas.Canvas,
    text: str,
    x: float,
    y: float,
    width: float,
    color: Color,
) -> None:
    pdf.setFillColor(Color(color.red, color.green, color.blue, alpha=0.08))
    pdf.setStrokeColor(Color(color.red, color.green, color.blue, alpha=0.48))
    pdf.roundRect(x, y, width, 24, 12, fill=1, stroke=1)
    pdf.setFont("Arial-Bold", 8)
    pdf.setFillColor(color)
    pdf.drawCentredString(x + width / 2, y + 8, text)


def metric_card(
    pdf: canvas.Canvas,
    x: float,
    y: float,
    width: float,
    label: str,
    value: str,
    note: str = "",
    value_color: Color = INK,
) -> None:
    rounded_card(pdf, x, y, width, 70)
    draw_text(pdf, label.upper(), x + 13, y + 49, 7.2, MUTED, True)
    draw_text(pdf, value, x + 13, y + 22, 19, value_color, True)
    if note:
        draw_right(pdf, note, x + width - 12, y + 25, 7.5, MUTED)


def check_row(
    pdf: canvas.Canvas,
    x: float,
    y: float,
    width: float,
    label: str,
    value: str,
    state: str,
) -> None:
    rounded_card(pdf, x, y, width, 27, fill=PANEL_2, radius=7)
    color = GREEN if state == "ok" else YELLOW if state == "warn" else RED
    symbol = "OK" if state == "ok" else "!" if state == "warn" else "X"
    pdf.setFillColor(Color(color.red, color.green, color.blue, alpha=0.14))
    pdf.roundRect(x + 7, y + 5, 20, 17, 5, fill=1, stroke=0)
    draw_text(pdf, symbol, x + 12, y + 10, 7.5, color, True)
    draw_text(pdf, label, x + 34, y + 9, 8.2, INK, True)
    draw_right(pdf, value, x + width - 10, y + 9, 7.5, MUTED)


def draw_header(pdf: canvas.Canvas, eyebrow: str, title: str, subtitle: str) -> None:
    draw_text(pdf, eyebrow.upper(), MARGIN, PAGE_H - 47, 8, CYAN, True)
    draw_text(pdf, title, MARGIN, PAGE_H - 76, 22, INK, True)
    draw_text(pdf, subtitle, MARGIN, PAGE_H - 95, 8.5, MUTED)


def page_one(pdf: canvas.Canvas) -> None:
    page_background(pdf, 1, "Market context")
    draw_header(
        pdf,
        "Historical context",
        "ES Long Strategy - Son Durum",
        "Son kapalı veri: 28 Temmuz 2026 UTC - ES.v.0 continuous - Live fiyat değildir",
    )
    pill(pdf, "DECISION: NO-TRADE", PAGE_W - 230, PAGE_H - 70, 120, RED)
    pill(pdf, "LIVE: LOCKED", PAGE_W - 102, PAGE_H - 70, 70, GREEN)

    gap = 10
    card_w = (PAGE_W - 2 * MARGIN - 3 * gap) / 4
    y = PAGE_H - 182
    metric_card(pdf, MARGIN, y, card_w, "Daily close", "7,494.75")
    metric_card(pdf, MARGIN + card_w + gap, y, card_w, "Daily RSI14", "48.34", "neutral")
    metric_card(
        pdf,
        MARGIN + 2 * (card_w + gap),
        y,
        card_w,
        "MACD histogram",
        "-10.97",
        "change +2.95",
        RED,
    )
    metric_card(
        pdf,
        MARGIN + 3 * (card_w + gap),
        y,
        card_w,
        "Context confirmation",
        "3 / 5",
        "entry gate yetersiz",
    )

    left_x = MARGIN
    left_w = 490
    right_x = left_x + left_w + 12
    right_w = PAGE_W - MARGIN - right_x
    panel_y = 78
    panel_h = 285
    rounded_card(pdf, left_x, panel_y, left_w, panel_h)
    rounded_card(pdf, right_x, panel_y, right_w, panel_h)
    draw_text(pdf, "Daily structure", left_x + 16, panel_y + panel_h - 28, 13, INK, True)
    draw_right(
        pdf,
        "DBN fixed-point -> display scale",
        left_x + left_w - 16,
        panel_y + panel_h - 27,
        7,
        MUTED,
    )

    levels = [
        ("SMA200", 7107.75, CYAN),
        ("SMA100", 7369.69, CYAN),
        ("Close", 7494.75, CYAN),
        ("SMA50", 7508.02, YELLOW),
        ("EMA20", 7511.57, YELLOW),
        ("SMA21", 7536.75, YELLOW),
    ]
    base_y = panel_y + 74
    chart_h = 155
    min_value = 7000.0
    max_value = 7600.0
    slot_w = 70
    for index, (label, value, color) in enumerate(levels):
        bar_x = left_x + 20 + index * (slot_w + 7)
        height = 55 + (value - min_value) / (max_value - min_value) * 90
        pdf.setFillColor(Color(color.red, color.green, color.blue, alpha=0.28))
        pdf.setStrokeColor(Color(color.red, color.green, color.blue, alpha=0.68))
        pdf.roundRect(bar_x, base_y, slot_w, height, 6, fill=1, stroke=1)
        draw_text(pdf, f"{value:,.2f}", bar_x + 4, base_y - 14, 7, INK, True)
        draw_text(pdf, label, bar_x + 4, base_y - 27, 6.8, MUTED)

    pdf.setFillColor(Color(RED.red, RED.green, RED.blue, alpha=0.08))
    pdf.setStrokeColor(Color(RED.red, RED.green, RED.blue, alpha=0.45))
    pdf.roundRect(left_x + 16, panel_y + 16, left_w - 32, 42, 8, fill=1, stroke=1)
    draw_text(pdf, "Support 7,411.75  |  Resistance 7,632.00", left_x + 29, panel_y + 39, 8.5, INK, True)
    draw_text(pdf, "ATR14 78.36  |  Stop reference 7,411.25", left_x + 29, panel_y + 25, 7.5, MUTED)
    draw_right(pdf, "ENTRY BLOCKED", left_x + left_w - 28, panel_y + 31, 10, RED, True)

    draw_text(pdf, "Entry gates", right_x + 16, panel_y + panel_h - 28, 13, INK, True)
    rows = [
        ("Full MA stack", "21 > 50 > 100 > 200", "ok"),
        ("Close >= EMA20", "7,494.75 < 7,511.57", "fail"),
        ("Hoffman slope / ATR", "-33.47%", "fail"),
        ("Minute RSI14", "74.39 - extended", "warn"),
        ("Trend Pullback", "false", "fail"),
        ("Breakout Acceptance", "false", "fail"),
        ("Support Reversal", "false", "fail"),
        ("MBO execution confirmation", "yok", "fail"),
    ]
    row_y = panel_y + panel_h - 65
    for label, value, state in rows:
        check_row(pdf, right_x + 14, row_y, right_w - 28, label, value, state)
        row_y -= 31


def draw_table(
    pdf: canvas.Canvas,
    x: float,
    y_top: float,
    widths: list[float],
    headers: list[str],
    rows: Iterable[list[str]],
) -> float:
    total_width = sum(widths)
    header_h = 25
    row_h = 27
    pdf.setFillColor(PANEL_2)
    pdf.setStrokeColor(LINE)
    pdf.roundRect(x, y_top - header_h, total_width, header_h, 7, fill=1, stroke=1)
    cursor = x
    for header, width in zip(headers, widths):
        draw_text(pdf, header.upper(), cursor + 7, y_top - 16, 6.3, MUTED, True)
        cursor += width
    y = y_top - header_h
    for row_index, row in enumerate(rows):
        pdf.setFillColor(PANEL if row_index % 2 == 0 else PANEL_2)
        pdf.setStrokeColor(LINE)
        pdf.rect(x, y - row_h, total_width, row_h, fill=1, stroke=1)
        cursor = x
        for col_index, (cell, width) in enumerate(zip(row, widths)):
            color = INK
            bold = col_index in (0, 1)
            if cell.startswith("+"):
                color = GREEN
            elif cell.startswith("-"):
                color = RED
            elif cell.startswith("FAIL"):
                color = RED
                bold = True
            draw_text(pdf, cell, cursor + 7, y - 17, 7.2, color, bold)
            cursor += width
        y -= row_h
    return y


def page_two(pdf: canvas.Canvas) -> None:
    page_background(pdf, 2, "Research gates")
    draw_header(
        pdf,
        "Purged forward diagnostic",
        "Overlap Temizlendi, Sample ve Cost Gate Eklendi",
        "Entry: next bar open - same setup/horizon overlap suppressed - contract roll outcome purged",
    )
    pill(pdf, "0 / 18 GATE PASS", PAGE_W - 216, PAGE_H - 70, 104, RED)
    pill(pdf, "DATA QA: PASS", PAGE_W - 103, PAGE_H - 70, 71, GREEN)

    headers = ["TF", "Setup", "Horizon", "Usable N", "Suppressed", "Hit rate", "After 1pt", "Gate"]
    widths = [55, 128, 62, 69, 75, 66, 78, 84]
    rows = [
        ["Daily", "Trend Pullback", "1 bar", "47", "0", "53.19%", "-2.543 pt", "FAIL N<100"],
        ["Daily", "Trend Pullback", "20 bar", "17", "26", "76.47%", "+40.074 pt", "FAIL N<100"],
        ["Daily", "Breakout", "5 bar", "14", "3", "92.86%", "+40.554 pt", "FAIL N<100"],
        ["Daily", "Breakout", "20 bar", "9", "5", "77.78%", "+65.278 pt", "FAIL N<100"],
        ["1-minute", "Trend Pullback", "5 bar", "7,888", "7,232", "47.62%", "-1.007 pt", "FAIL COST"],
        ["1-minute", "Trend Pullback", "20 bar", "4,470", "10,650", "49.53%", "-1.010 pt", "FAIL COST"],
        ["1-minute", "Breakout", "20 bar", "2,803", "2,241", "48.91%", "-0.954 pt", "FAIL COST"],
        ["1-minute", "Support Reversal", "5 bar", "3,924", "5,311", "47.96%", "-0.932 pt", "FAIL COST"],
    ]
    table_y = draw_table(pdf, MARGIN, PAGE_H - 128, widths, headers, rows)

    note_y = table_y - 18
    note_gap = 10
    note_w = (PAGE_W - 2 * MARGIN - 2 * note_gap) / 3
    notes = [
        (
            "Ne düzeldi?",
            "Overlapping windows bağımsız trade gibi sayılmıyor. Aynı setup/horizon açıkken gelen candidate suppressed_overlap olarak tutuluyor.",
            CYAN,
        ),
        (
            "Ne öğrendik?",
            "Daily Breakout pozitif görünüyor fakat sample çok küçük. Minute setup'larda sample yeterli, cost sonrası expectancy negatif.",
            YELLOW,
        ),
        (
            "Karar",
            "Hiçbir setup research_gate_passed olmadı. Sistem bunu Long signal veya order'a çevirmiyor; NO-TRADE doğru sonuç.",
            RED,
        ),
    ]
    for index, (title, text, color) in enumerate(notes):
        x = MARGIN + index * (note_w + note_gap)
        rounded_card(pdf, x, note_y - 86, note_w, 86)
        draw_text(pdf, title, x + 12, note_y - 21, 10, color, True)
        paragraph(pdf, text, x + 12, note_y - 39, note_w - 24, 7.3, MUTED, 10)

    test_y = 52
    test_gap = 8
    test_w = (PAGE_W - 2 * MARGIN - 3 * test_gap) / 4
    tests = [
        ("17 / 17", "Release warnings-as-errors"),
        ("17 / 17", "ASan + UBSan"),
        ("19 / 19", "Databento Release"),
        ("exit 64", "Negative live gate"),
    ]
    for index, (value, label) in enumerate(tests):
        x = MARGIN + index * (test_w + test_gap)
        rounded_card(pdf, x, test_y, test_w, 43, fill=Color(0.1, 0.3, 0.24, alpha=1))
        draw_text(pdf, value, x + 11, test_y + 23, 11, GREEN, True)
        draw_text(pdf, label, x + 11, test_y + 10, 6.7, MUTED)


def page_three(pdf: canvas.Canvas) -> None:
    page_background(pdf, 3, "Walk-forward evidence")
    draw_header(
        pdf,
        "Session-aware blocked walk-forward",
        "Train Gate Geçmezse Untouched Test Boş Kalır",
        "CME Central Time + US DST - 20-bar embargo - fold/session gap outcomes purged",
    )
    pill(pdf, "SELECTED FOLDS: 0", PAGE_W - 256, PAGE_H - 70, 124, RED)
    pill(pdf, "LEAKAGE GATE: PASS", PAGE_W - 124, PAGE_H - 70, 92, GREEN)

    gap = 10
    card_w = (PAGE_W - 2 * MARGIN - 3 * gap) / 4
    y = PAGE_H - 180
    metric_card(pdf, MARGIN, y, card_w, "RTH bars", "99,029", "08:30-15:00 CT")
    metric_card(pdf, MARGIN + card_w + gap, y, card_w, "ETH bars", "255,107")
    metric_card(pdf, MARGIN + 2 * (card_w + gap), y, card_w, "Blocked folds", "3 + 5 + 5")
    metric_card(
        pdf,
        MARGIN + 3 * (card_w + gap),
        y,
        card_w,
        "Untouched selected OOS",
        "0",
        "fail-closed",
        RED,
    )

    headers = ["Session / Setup", "1 bar", "5 bar", "20 bar", "Fold selection"]
    widths = [196, 105, 105, 105, 162]
    rows = [
        ["RTH Trend Pullback", "-0.985 pt", "-1.007 pt", "-0.722 pt", "0 / 5"],
        ["RTH Breakout", "-0.945 pt", "-1.091 pt", "-0.854 pt", "0 / 5"],
        ["RTH Support Reversal", "-1.005 pt", "-1.127 pt", "-1.674 pt", "0 / 5"],
        ["ETH Trend Pullback", "-1.020 pt", "-1.068 pt", "-1.236 pt", "0 / 5"],
        ["ETH Breakout", "-1.094 pt", "-1.196 pt", "-1.068 pt", "0 / 5"],
        ["ETH Support Reversal", "-0.982 pt", "-0.979 pt", "-1.355 pt", "0 / 5"],
    ]
    table_y = draw_table(pdf, MARGIN, PAGE_H - 205, widths, headers, rows)

    box_y = table_y - 92
    box_gap = 10
    box_w = (PAGE_W - 2 * MARGIN - 2 * box_gap) / 3
    boxes = [
        (
            "Blocked protocol",
            "Her fold Train -> 20-bar Embargo -> untouched Test sırasını izliyor. Fold boundary outcome'ları sonucu kirletemiyor.",
            CYAN,
        ),
        (
            "Selection sonucu",
            "Minimum N ve 1-point cost gate birlikte geçilmedi. Bu yüzden selected Test tarafında observation bilinçli olarak sıfır.",
            YELLOW,
        ),
        (
            "Fixed-spec OOS",
            "Tablodaki tüm ortalamalar cost sonrası negatif. Bunlar rejection evidence; executed strategy P&L değildir.",
            RED,
        ),
    ]
    for index, (title, text, color) in enumerate(boxes):
        x = MARGIN + index * (box_w + box_gap)
        rounded_card(pdf, x, box_y, box_w, 78)
        draw_text(pdf, title, x + 12, box_y + 53, 9.5, color, True)
        paragraph(pdf, text, x + 12, box_y + 35, box_w - 24, 7.3, MUTED, 9.5)

    rounded_card(pdf, MARGIN, 48, PAGE_W - 2 * MARGIN, 45, fill=PANEL_2)
    draw_text(pdf, "NET KARAR", MARGIN + 14, 70, 8, RED, True)
    draw_text(
        pdf,
        "Daily 3 fold, RTH 5 fold ve ETH 5 fold: selected_folds=0 -> NO-TRADE.",
        MARGIN + 88,
        68,
        9,
        INK,
        True,
    )
    draw_right(
        pdf,
        "Threshold tuning yapılmadı",
        PAGE_W - MARGIN - 14,
        68,
        7.5,
        MUTED,
    )


def page_four(pdf: canvas.Canvas) -> None:
    page_background(pdf, 4, "Engineering evidence")
    draw_header(
        pdf,
        "Engineering evidence",
        "Bu Turda Sisteme Eklenen Koruma Katmanları",
        "Software correctness kanıtı ile alpha kanıtı birbirinden ayrıldı",
    )

    left_w = 380
    right_x = MARGIN + left_w + 12
    right_w = PAGE_W - MARGIN - right_x
    y = 84
    h = PAGE_H - 210
    rounded_card(pdf, MARGIN, y, left_w, h)
    rounded_card(pdf, right_x, y, right_w, h)
    draw_text(pdf, "Kod değişiklikleri", MARGIN + 16, y + h - 28, 13, INK, True)
    changes = [
        ("1", "PurgedForwardAnalyzer", "Fixed-capacity ve deterministic forward outcome takip katmanı."),
        ("2", "CME SessionClock", "RTH/ETH, maintenance, weekend ve DST geçişleri exact test edildi."),
        ("3", "Blocked walk-forward", "Train, Embargo ve untouched Test state machine ile ayrıldı."),
        ("4", "Boundary purge", "Roll, fold ve session gap unresolved outcome'ları sonuçtan çıkarıldı."),
        ("5", "Known-answer tests", "Selection, no-overlap, embargo, DST ve fail-closed senaryoları."),
    ]
    cursor_y = y + h - 63
    for number, title, text in changes:
        pdf.setFillColor(Color(CYAN.red, CYAN.green, CYAN.blue, alpha=0.14))
        pdf.roundRect(MARGIN + 16, cursor_y - 4, 24, 24, 7, fill=1, stroke=0)
        draw_text(pdf, number, MARGIN + 24, cursor_y + 3, 9, CYAN, True)
        draw_text(pdf, title, MARGIN + 52, cursor_y + 8, 9, INK, True)
        paragraph(pdf, text, MARGIN + 52, cursor_y - 7, left_w - 74, 7.2, MUTED, 9)
        cursor_y -= 58

    draw_text(pdf, "Data ve runtime evidence", right_x + 16, y + h - 28, 13, INK, True)
    evidence = [
        ("1,557", "daily OHLCV", "invalid 0"),
        ("354,136", "minute OHLCV", "invalid 0"),
        ("751,305", "statistics", "timestamp regression 0"),
        ("20 / 4", "daily / minute roll transition", "explicitly tracked"),
        ("$1.353084", "actual context package cost", "official Batch"),
        ("SHA-256", "all package files", "verified"),
    ]
    grid_gap = 10
    grid_w = (right_w - 42) / 2
    for index, (value, label, note) in enumerate(evidence):
        col = index % 2
        row = index // 2
        card_x = right_x + 16 + col * (grid_w + grid_gap)
        card_y = y + h - 105 - row * 76
        rounded_card(pdf, card_x, card_y, grid_w, 62, fill=PANEL_2)
        draw_text(pdf, value, card_x + 12, card_y + 35, 14, GREEN, True)
        draw_text(pdf, label, card_x + 12, card_y + 20, 7.2, INK, True)
        draw_text(pdf, note, card_x + 12, card_y + 8, 6.5, MUTED)

    pdf.setFillColor(Color(YELLOW.red, YELLOW.green, YELLOW.blue, alpha=0.08))
    pdf.setStrokeColor(Color(YELLOW.red, YELLOW.green, YELLOW.blue, alpha=0.42))
    pdf.roundRect(right_x + 16, y + 18, right_w - 32, 67, 9, fill=1, stroke=1)
    draw_text(pdf, "Kritik ayrım", right_x + 30, y + 62, 9, YELLOW, True)
    paragraph(
        pdf,
        "Tests green demek parser, state ve fail-closed davranışı doğru demektir. Profitability veya live readiness demek değildir.",
        right_x + 30,
        y + 45,
        right_w - 60,
        8,
        INK,
        11,
    )


def page_five(pdf: canvas.Canvas) -> None:
    page_background(pdf, 5, "Next gates")
    draw_header(
        pdf,
        "Next gates",
        "Bundan Sonra Ne Yapacağız?",
        "Data hazır; sonraki adımlar yeni historical charge gerektirmiyor",
    )

    steps = [
        (
            "01",
            "Roll adjustment",
            "Continuous contract geçişleri price-return ve indicator katmanında kontrollü olarak ele alınacak.",
            YELLOW,
        ),
        (
            "02",
            "Parameter neighborhood",
            "Predeclared grid yalnız Train fold'da seçilecek; stability yalnız sonraki untouched fold'da ölçülecek.",
            VIOLET,
        ),
        (
            "03",
            "Real cost / fill",
            "Commission, spread, slippage, impact ve conservative queue/fill modeli instrument bazında eklenecek.",
            CYAN,
        ),
        (
            "04",
            "MBO confirmation",
            "OFI, Book Imbalance, aggressive flow, spread ve Volume Profile execution gate olarak eklenecek.",
            GREEN,
        ),
        (
            "05",
            "Paper OMS soak",
            "RiskGateway, stop reference, position sizing, daily loss ve disconnect senaryoları Paper modunda koşacak.",
            GREEN,
        ),
        (
            "06",
            "IBKR certification",
            "Real broker mapping ve reconciliation tamamlanmadan --live kilidi açılmayacak.",
            RED,
        ),
    ]
    start_y = PAGE_H - 145
    row_h = 65
    for index, (number, title, text, color) in enumerate(steps):
        col = index % 2
        row = index // 2
        x = MARGIN + col * ((PAGE_W - 2 * MARGIN) / 2 + 6)
        width = (PAGE_W - 2 * MARGIN) / 2 - 6
        y = start_y - row * (row_h + 12)
        rounded_card(pdf, x, y - row_h, width, row_h)
        pdf.setFillColor(Color(color.red, color.green, color.blue, alpha=0.14))
        pdf.roundRect(x + 13, y - 49, 39, 39, 10, fill=1, stroke=0)
        draw_text(pdf, number, x + 23, y - 35, 11, color, True)
        draw_text(pdf, title, x + 64, y - 25, 10.5, INK, True)
        paragraph(pdf, text, x + 64, y - 41, width - 80, 7.4, MUTED, 9.5)

    rounded_card(pdf, MARGIN, 71, PAGE_W - 2 * MARGIN, 82, fill=PANEL_2)
    draw_text(pdf, "Operator için net sonuç", MARGIN + 18, 126, 12, CYAN, True)
    paragraph(
        pdf,
        "Şu anda tahmini Long pozisyon alınmıyor. Daily structure tamamen bearish değil; fakat fast trend, Hoffman slope, minute RSI ve MBO execution confirmation birlikte entry'yi desteklemiyor. En doğru sistem davranışı NO-TRADE ve --live LOCKED.",
        MARGIN + 18,
        107,
        PAGE_W - 2 * MARGIN - 36,
        9,
        INK,
        12,
    )
    draw_text(
        pdf,
        "Bu rapor yatırım tavsiyesi değildir; research ve engineering evidence dokümanıdır.",
        MARGIN + 18,
        80,
        7.3,
        MUTED,
    )


def build_pdf() -> Path:
    setup_fonts()
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    pdf = canvas.Canvas(str(OUTPUT), pagesize=landscape(A4), pageCompression=1)
    pdf.setTitle("USFQ Research Report TR - 2026-07-29")
    pdf.setAuthor("USFQ / Codex")
    for render_page in (page_one, page_two, page_three, page_four, page_five):
        render_page(pdf)
        pdf.showPage()
    pdf.save()
    return OUTPUT


if __name__ == "__main__":
    print(build_pdf())
