#!/usr/bin/env python3
"""Make chapters/*.typ from ../README.md and ../docs/*.md, so the manual and the
repository's Markdown are one text. A small converter for the Markdown these
files use: headings, paragraphs, lists, tables, fenced code, `code`, **bold**,
[links](url)."""
import pathlib
import re
import sys

root = pathlib.Path(__file__).resolve().parents[2]
out_dir = root / "manual" / "chapters"

# link targets of the Markdown mapped to the manual's pages
PAGES = {
    "docs/wire.md": "08-wire.html",
    "docs/master.md": "07-master.html",
    "docs/porting.md": "09-porting.html",
    "#example-lsd": "06-lsd.html",
}


def split_code(text):
    """[(is_code, text)] of a line's `code` spans"""
    parts, last = [], 0
    for m in re.finditer(r"`([^`]+)`", text):
        if m.start() > last:
            parts.append((False, text[last:m.start()]))
        parts.append((True, m.group(1)))
        last = m.end()
    if last < len(text):
        parts.append((False, text[last:]))
    return parts


ESC = re.compile(r"([\\#$@*_<>\[\]~`])")


def plain(text):
    """text outside code, links and bold, escaped for Typst markup"""
    return ESC.sub(r"\\\1", text)


def inline(text):
    out = []
    for is_code, t in split_code(text):
        if is_code:
            # a raw span cannot hold a backtick; none of ours do
            out.append("`" + t + "`")
            continue
        pos = 0
        for m in re.finditer(r"\[([^\]]+)\]\(([^)]+)\)|\*\*([^*]+)\*\*", t):
            out.append(plain(t[pos:m.start()]))
            if m.group(3) is not None:
                out.append("*" + plain(m.group(3)) + "*")
            else:
                label, url = m.group(1), m.group(2)
                url = PAGES.get(url, url)
                if re.match(r"https?://", url):
                    out.append('#link("%s")[%s]' % (url, plain(label)))
                elif url.endswith(".html"):
                    out.append('#link("%s")[%s]' % (url, plain(label)))
                else:
                    out.append(plain(label))
            pos = m.end()
        out.append(plain(t[pos:]))
    return "".join(out)


def split_row(line):
    """the cells of a Markdown table row: '|' inside a code span is text"""
    line = line.strip()
    if line.startswith("|"):
        line = line[1:]
    if line.endswith("|"):
        line = line[:-1]
    cells, cur, in_code = [], "", False
    for ch in line:
        if ch == "`":
            in_code = not in_code
        if ch == "|" and not in_code:
            cells.append(cur.strip())
            cur = ""
        else:
            cur += ch
    cells.append(cur.strip())
    return cells


def table(lines):
    rows = [split_row(l) for l in lines]
    head, body = rows[0], rows[2:]
    n = len(head)
    cols = "(" + ", ".join(["auto"] * (n - 1) + ["1fr"]) + ",)"
    cells = []
    for r in [head] + body:
        r = (r + [""] * n)[:n]
        cells.append("  " + ", ".join("[%s]" % inline(c) for c in r) + ",")
    header = "  table.header(" + ", ".join("[*%s*]" % inline(c) for c in head) + "),"
    return "#wide-table(%s,\n%s\n%s\n)\n" % (cols, header, "\n".join(cells[1:]))


def convert(md, level_shift):
    """Markdown to Typst; a '## ' heading becomes level `1 + level_shift`... the
    chapter's own title is the page's h1, so '##' is a Typst level 2"""
    lines = md.split("\n")
    out, i = [], 0
    while i < len(lines):
        line = lines[i]
        m = re.match(r"```(\w*)\s*$", line)
        if m:
            j = i + 1
            while j < len(lines) and not lines[j].startswith("```"):
                j += 1
            out.append("```%s\n%s\n```\n" % (m.group(1), "\n".join(lines[i + 1:j])))
            i = j + 1
            continue
        m = re.match(r"(#{1,6}) (.*)", line)
        if m:
            depth = len(m.group(1)) - level_shift
            if depth >= 1:
                out.append("%s %s\n" % ("=" * (depth + 1), inline(m.group(2))))
            i += 1
            continue
        if line.startswith("|"):
            j = i
            while j < len(lines) and lines[j].startswith("|"):
                j += 1
            out.append(table(lines[i:j]))
            i = j
            continue
        m = re.match(r"(- |\d+\. )(.*)", line)
        if m:
            mark = "- " if m.group(1) == "- " else "+ "
            text = m.group(2)
            j = i + 1
            while j < len(lines) and re.match(r"  +\S", lines[j]):
                text += " " + lines[j].strip()
                j += 1
            out.append(mark + inline(text))
            i = j
            if not (i < len(lines) and re.match(r"(- |\d+\. )", lines[i])):
                out.append("")
            continue
        if not line.strip():
            out.append("")
            i += 1
            continue
        j = i
        para = []
        while j < len(lines) and lines[j].strip() and not re.match(r"(```|#{1,6} |\||- |\d+\. )", lines[j]):
            para.append(lines[j].strip())
            j += 1
        out.append(inline(" ".join(para)))
        i = j
    return "\n".join(out).rstrip() + "\n"


def sections(md):
    """{heading: text} of a Markdown file by its '## ' and '### ' headings, in
    order; the text before the first heading is under ''"""
    result, key, buf = {}, "", []
    for line in md.split("\n"):
        m = re.match(r"(##|###) (.*)", line)
        if m:
            result[key] = "\n".join(buf)
            key, buf = m.group(2).strip(), [line]
        else:
            if key == "" and line.startswith("# "):
                continue
            buf.append(line)
    result[key] = "\n".join(buf)
    return result


def need(sec, name):
    for k in sec:
        if k.startswith(name):
            return sec[k]
    sys.exit("gen_docs: README.md has no section starting '%s'" % name)


def main():
    readme = (root / "README.md").read_text()
    sec = sections(readme)
    out_dir.mkdir(exist_ok=True)

    def chap(name, text, shift):
        (out_dir / (name + ".typ")).write_text(
            "// made by tools/gen_docs.py: edit the repository's Markdown\n#import \"/template.typ\": *\n" + convert(text, shift))

    # README: '##' and '###' are both a Typst level 2 inside a chapter
    chap("01-overview", sec[""] + "\n" + need(sec, "Three ways to use it"), 1)
    chap("02-shim", need(sec, "1. The ENet shim"), 2)
    chap("03-configuration", need(sec, "2. Configuration"), 2)
    chap("04-native-api", need(sec, "3. The native API") + "\n" + need(sec, "The client"), 2)
    chap("05-build", need(sec, "Build") + "\n" + need(sec, "The master server"), 1)
    chap("06-lsd", need(sec, "Example: LSD"), 1)
    chap("10-layout-tests", need(sec, "Layout") + "\n" + need(sec, "Tests"), 1)
    for name, f in (("07-master", "master.md"), ("08-wire", "wire.md"), ("09-porting", "porting.md")):
        text = (root / "docs" / f).read_text()
        text = re.sub(r"\A# .*\n", "", text)
        chap(name, text, 1)
    print("chapters:", len(list(out_dir.glob("*.typ"))))


main()
