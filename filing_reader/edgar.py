"""Reads filings from the SEC's EDGAR system."""

import datetime
import html
import html.parser
import json
import re
import time
import urllib.error
import urllib.request

DATA = "https://data.sec.gov"
ARCHIVE = "https://www.sec.gov/Archives/edgar/data"
SECONDS_BETWEEN_REQUESTS = 0.5  # Far below the SEC's limit of ten a second, which others share.
PAUSES = (660, 1320)  # Seconds to wait when told to slow down. The SEC's own pause is ten minutes.
RESULTS_ITEM = "2.02"  # "Results of Operations and Financial Condition"
MAX_DAYS_TO_RELEASE = 75
MAX_DAYS_TO_REPORT = 100


class Client:
    """Downloads files once and keeps them in a directory.

    The SEC asks automated tools to say who runs them, so `contact` should be an email address.
    """

    def __init__(self, contact, cache):
        self.headers = {"User-Agent": f"SignalForge filing reader {contact}"}
        self.cache = cache
        self.next_request = 0.0

    def get(self, url):
        path = self.cache / re.sub(r"[^\w.-]", "_", url.split("://")[1])
        if not path.exists():
            data = self.download(url)
            path.parent.mkdir(parents=True, exist_ok=True)
            partial = path.with_name(path.name + ".part")
            partial.write_bytes(data)
            partial.replace(path)  # An interrupted download must not look complete.
        return path.read_bytes()

    def download(self, url):
        request = urllib.request.Request(url, headers=self.headers)
        for pause in (*PAUSES, None):
            time.sleep(max(0.0, self.next_request - time.monotonic()))
            self.next_request = time.monotonic() + SECONDS_BETWEEN_REQUESTS
            try:
                with urllib.request.urlopen(request, timeout=120) as response:
                    return response.read()
            except urllib.error.HTTPError as error:
                if error.code != 429 or pause is None:
                    raise
                print(f"The SEC asked to slow down. Waiting {pause // 60} minutes.", flush=True)
                time.sleep(pause)

    def get_json(self, url):
        return json.loads(self.get(url))


def days_between(earlier, later):
    parse = datetime.date.fromisoformat
    return (parse(later) - parse(earlier)).days


def list_filings(client, cik, since):
    """A company's filings since a date, oldest first."""
    main = client.get_json(f"{DATA}/submissions/CIK{cik:010d}.json")["filings"]
    pages = [main["recent"]]
    # Companies that file a lot, such as banks, have only their last weeks in the first page.
    pages += [
        client.get_json(f"{DATA}/submissions/{page['name']}")
        for page in main["files"]
        if page["filingTo"] >= since
    ]
    names = ("accessionNumber", "form", "filingDate", "reportDate", "items")
    rows = [dict(zip(names, row)) for page in pages for row in zip(*(page[n] for n in names))]
    kept = {r["accessionNumber"]: r for r in rows if r["filingDate"] >= since}
    return sorted(kept.values(), key=lambda r: (r["filingDate"], r["accessionNumber"]))


def pair_releases(filings):
    """Matches each quarterly or annual report with the results the company announced before it.

    Returns (release, report) pairs. If results were announced more than once, the last counts,
    because earlier ones are often a preview.
    """
    releases = [
        f for f in filings if f["form"] == "8-K" and RESULTS_ITEM in f["items"].split(",")
    ]
    pairs = []
    for report in filings:
        if report["form"] not in ("10-Q", "10-K"):
            continue
        end = report["reportDate"]
        matching = [
            r
            for r in releases
            if end < r["filingDate"] <= report["filingDate"]
            and days_between(end, r["filingDate"]) <= MAX_DAYS_TO_RELEASE
            and days_between(r["filingDate"], report["filingDate"]) <= MAX_DAYS_TO_REPORT
        ]
        if matching:
            pairs.append((matching[-1], report))
    return pairs


def read_release(client, cik, accession):
    """The text of the press release attached to an 8-K, or None if there isn't one."""
    folder = f"{ARCHIVE}/{cik}/{accession.replace('-', '')}"
    index = client.get(f"{folder}/{accession}-index.htm").decode("utf-8", "replace")
    documents = {}
    for row in re.findall(r"<tr\b.*?</tr>", index, re.S | re.I):
        link = re.search(r'href="[^"]*/([^"/]+)"', row)
        cells = [re.sub(r"<[^>]*>", "", c).strip() for c in re.findall(r"<td.*?</td>", row, re.S)]
        for cell in cells:
            if link and re.fullmatch(r"EX-99(\.0?1)?", cell, re.I):
                documents.setdefault(cell.upper(), link.group(1))
    for kind in ("EX-99.1", "EX-99.01", "EX-99"):
        if kind in documents:
            document = client.get(f"{folder}/{documents[kind]}")
            return to_text(document.decode("utf-8", "replace")) or None
    return None


class TextExtractor(html.parser.HTMLParser):
    """Turns HTML into lines of text. A table row becomes one line with | between its cells.

    Some releases put the whole page in a table for its layout. A table inside a cell therefore
    starts new lines, and so do the paragraphs of a row's only cell.
    """

    BLOCKS = {"p", "div", "br", "li", "h1", "h2", "h3", "h4", "h5", "h6", "table", "tr", "hr"}
    HIDDEN = {"script", "style", "title"}

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.lines = [""]
        self.rows = []  # Cells of each open row, because tables can be nested.
        self.hidden = 0

    def handle_starttag(self, tag, attributes):
        if tag in self.HIDDEN:
            self.hidden += 1
        elif tag == "table" and self.rows:
            self.end_row(self.rows[-1])
        elif tag == "tr":
            self.lines.append("")
            self.rows.append([])
        elif tag in ("td", "th") and self.rows:
            self.rows[-1].append("")
        elif tag in self.BLOCKS and not self.rows:
            self.lines.append("")
        elif tag in self.BLOCKS:
            self.handle_data("\n")

    def handle_endtag(self, tag):
        if tag in self.HIDDEN:
            self.hidden = max(0, self.hidden - 1)
        elif tag == "tr" and self.rows:
            self.end_row(self.rows.pop())
        elif tag in self.BLOCKS and not self.rows:
            self.lines.append("")
        elif tag in self.BLOCKS:
            self.handle_data("\n")

    def end_row(self, cells):
        """Writes out the cells read so far, and empties them."""
        filled = [cell for cell in cells if cell.strip()]
        self.lines += filled[0].split("\n") if len(filled) == 1 else [join_cells(cells)]
        self.lines.append("")
        cells[:] = [""] if cells else []

    def handle_data(self, data):
        if self.hidden:
            return
        if self.rows:
            if self.rows[-1]:
                self.rows[-1][-1] += data
        else:
            self.lines[-1] += data


def join_cells(cells):
    """Filings often put "$", "(" and ")" in cells of their own, so these join their number."""
    joined = []
    for cell in (" ".join(c.split()) for c in cells):
        if not cell:
            continue
        if joined and (cell in (")", "%", ")%") or re.fullmatch(r"[$(\s-]+", joined[-1])):
            joined[-1] += cell
        else:
            joined.append(cell)
    return " | ".join(joined)


def to_text(document):
    # Exhibits come with a header around the document itself.
    if body := re.search(r"<TEXT>(.*?)(</TEXT>|$)", document, re.S):
        document = body.group(1)
    document = re.sub(r"\.{4,}", " ", document)  # Dots that lead the eye across a page.
    if not re.search(r"<(html|div|p|table|font)\b", document, re.I):
        lines = html.unescape(document).splitlines()
        return "\n".join(line.rstrip() for line in lines if line.strip())
    extractor = TextExtractor()
    extractor.feed(document)
    extractor.close()
    lines = (" ".join(line.split()) for line in extractor.lines)
    return "\n".join(line for line in lines if line)
