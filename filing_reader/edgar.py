"""Reads filings from the SEC's EDGAR system."""

import datetime
import html
import html.parser
import json
import re
import time
import urllib.request

DATA = "https://data.sec.gov"
ARCHIVE = "https://www.sec.gov/Archives/edgar/data"
SECONDS_BETWEEN_REQUESTS = 0.2  # The SEC allows ten requests a second.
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
            time.sleep(max(0.0, self.next_request - time.monotonic()))
            self.next_request = time.monotonic() + SECONDS_BETWEEN_REQUESTS
            request = urllib.request.Request(url, headers=self.headers)
            with urllib.request.urlopen(request, timeout=120) as response:
                data = response.read()
            path.parent.mkdir(parents=True, exist_ok=True)
            partial = path.with_name(path.name + ".part")
            partial.write_bytes(data)
            partial.replace(path)  # An interrupted download must not look complete.
        return path.read_bytes()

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
    folder = accession.replace("-", "")
    submission = client.get(f"{ARCHIVE}/{cik}/{folder}/{accession}.txt").decode("utf-8", "replace")
    documents = {}
    for document in re.findall(r"<DOCUMENT>(.*?)</DOCUMENT>", submission, re.S):
        kind = re.search(r"<TYPE>([^\s<]+)", document)
        body = re.search(r"<TEXT>(.*)</TEXT>", document, re.S)
        if kind and body:
            documents.setdefault(kind.group(1).upper(), body.group(1))
    for kind in ("EX-99.1", "EX-99.01", "EX-99"):
        if kind in documents:
            text = to_text(documents[kind])
            return text or None
    return None


class TextExtractor(html.parser.HTMLParser):
    """Turns HTML into lines of text. A table row becomes one line with | between its cells."""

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
        elif tag == "tr":
            self.lines.append("")
            self.rows.append([])
        elif tag in ("td", "th") and self.rows:
            self.rows[-1].append("")
        elif tag in self.BLOCKS and not self.rows:
            self.lines.append("")
        elif tag in self.BLOCKS:
            self.handle_data(" ")

    def handle_endtag(self, tag):
        if tag in self.HIDDEN:
            self.hidden = max(0, self.hidden - 1)
        elif tag == "tr" and self.rows:
            line = join_cells(self.rows.pop())
            if self.rows:
                self.handle_data(f" {line} ")
            else:
                self.lines += [line, ""]
        elif tag in self.BLOCKS and not self.rows:
            self.lines.append("")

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
    if not re.search(r"<(html|div|p|table|font)\b", document, re.I):
        lines = html.unescape(document).splitlines()
        return "\n".join(line.rstrip() for line in lines if line.strip())
    extractor = TextExtractor()
    extractor.feed(document)
    extractor.close()
    lines = (" ".join(line.split()) for line in extractor.lines)
    return "\n".join(line for line in lines if line)
