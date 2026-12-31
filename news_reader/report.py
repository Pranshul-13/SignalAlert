"""Writes a page that shows each company's score with its recent news beside it.

Usage: python3 -m news_reader.report --rank out/rank --out out/report.html

DIR of --rank is what `signalforge rank` wrote. The news never changes a score or the order. The
page holds headlines and is based on licensed prices, so it is only for the person who downloaded
them.
"""

import argparse
import collections
import csv
import datetime
import html
import re
from pathlib import Path

from news_reader import alpaca, rating

DAYS_OF_NEWS = 14
HEADLINES = 3
# Two ratings of a company tell the same story if their headlines are the same, or if they rate it
# the same way, came within DAYS_OF_A_STORY of each other and their headlines share SAME_STORY of
# their words. The words of FILLER don't count.
SAME_STORY = 0.6
DAYS_OF_A_STORY = 3
FILLER = frozenset("a an and are as at by for from in is it its of on s the to with".split())
GROUPS = {
    "fundamentals": "Business",
    "momentum": "Trend",
    "valuation": "Value",
    "risk": "Safety",
}


def news_score(good, bad):
    """0 to 100 from the importances of good and bad news. 50 is balanced, or no news.

    The 3 keeps a single small item from giving an extreme score.
    """
    return 50 + 50 * (good - bad) / (good + bad + 3)


def read_ranking(directory):
    """Rows of ranking.csv from the best score to the worst, and the last day with prices."""
    with (directory / "market" / "tickers.csv").open(encoding="utf-8") as file:
        periods = csv.DictReader(file)
        tickers = {row["security_id"]: row["ticker"] for row in periods if not row["to"]}
    with (directory / "market" / "calendar.csv").open(encoding="utf-8") as file:
        last_day = max(line.strip() for line in list(file)[1:])
    with (directory / "ranking.csv").open(encoding="utf-8") as file:
        rows = [
            {"ticker": tickers[row["security_id"]], "score": float(row["score"])}
            | {group: float(row[group]) for group in GROUPS}
            for row in csv.DictReader(file)
        ]
    return sorted(rows, key=lambda row: (-row["score"], row["ticker"])), last_day


def words(headline):
    return set(re.findall(r"\d+(?:[.,]\d+)*|[^\W\d_]+", headline.lower())) - FILLER


def similar(first, second):
    """Whether two headlines are alike enough to be one story.

    Different figures mean different news, such as two analysts' price targets.
    """
    a, b = words(first), words(second)
    if not a or not b:
        return False
    figures = [{word for word in found if word[0].isdigit()} for found in (a, b)]
    if all(figures) and figures[0] != figures[1]:
        return False
    return len(a & b) / len(a | b) >= SAME_STORY


def one_per_story(rows, headlines):
    """The rows without repeats. Of each story, the one that comes first in `rows` stays."""
    kept = []
    for row in rows:
        headline = headlines.get(row["id"], "")
        known_at = alpaca.moment(row["known_at"])
        repeated = any(
            (headline and headline.lower() == headlines.get(other["id"], "").lower())
            or (
                row["effect"] == other["effect"]
                and abs(known_at - alpaca.moment(other["known_at"]))
                <= datetime.timedelta(days=DAYS_OF_A_STORY)
                and similar(headline, headlines.get(other["id"], ""))
            )
            for other in kept
        )
        if not repeated:
            kept.append(row)
    return kept


def recent_news(ratings, articles, until):
    """Per company: the news score, the number of each kind, and the news that matters most."""
    since = until - datetime.timedelta(days=DAYS_OF_NEWS)
    headlines = {article["id"]: article["headline"].strip() for article in articles}
    by_company = collections.defaultdict(list)
    for row in ratings:
        if since < alpaca.moment(row["known_at"]) <= until:
            by_company[row["company"]].append(row)
    found = {}
    for company in alpaca.COMPANIES:
        # The most important first, and the newest first among equals.
        rows = sorted(by_company[company], key=lambda row: row["known_at"], reverse=True)
        rows.sort(key=lambda row: -row["importance"])
        rows = one_per_story(rows, headlines)
        weight = {
            effect: sum(row["importance"] for row in rows if row["effect"] == effect)
            for effect in rating.EFFECTS
        }
        shown = [
            row | {"headline": headlines[row["id"]]}
            for row in rows
            if row["effect"] != "neutral" and headlines.get(row["id"])
        ][:HEADLINES]
        found[company] = {
            "score": news_score(weight["good"], weight["bad"]),
            "count": collections.Counter(row["effect"] for row in rows),
            "shown": shown,
        }
    return found


def bar(value, kind):
    return f'<span class="bar {kind}"><i style="width:{value:.0f}%"></i></span><b>{value:.0f}</b>'


def news_cell(news):
    count = news["count"]
    if not count["good"] and not count["bad"]:
        return '<span class="soft">No clear news</span>'
    return (
        f"{bar(news['score'], 'news')}<small>{count['good']} good, {count['bad']} bad,"
        f" {count['neutral']} neutral</small>"
    )


def headline_list(news):
    items = "".join(
        f'<li class="{row["effect"]}"><b>{row["effect"].title()}, '
        f"{('small', 'notable', 'major')[row['importance'] - 1]}</b> "
        f"<time>{row['known_at'][:10]}</time> {html.escape(row['headline'])}</li>"
        for row in news["shown"]
    )
    return f"<ul>{items}</ul>" if items else ""


def page(ranked, last_day, news, until, unrated=0):
    """The whole page as HTML. It loads nothing from the internet.

    `unrated` is the number of recent articles that have no rating, which the page then says.
    """
    rows = "".join(
        f"""<tr><td class="place">{place}</td>
<td class="company"><b>{html.escape(rating.NAMES[row["ticker"]])}</b> {row["ticker"]}</td>
<td class="score">{bar(row["score"], "total")}</td>
{"".join(f'<td data-l="{name}">{row[group]:.0f}</td>' for group, name in GROUPS.items())}
<td class="newscell">{news_cell(news[row["ticker"]])}</td></tr>
<tr class="more"><td></td><td colspan="7">{headline_list(news[row["ticker"]])}</td></tr>"""
        for place, row in enumerate(ranked, 1)
    )
    missing = sorted(set(alpaca.COMPANIES) - {row["ticker"] for row in ranked})
    left_out = (
        f"<p>Not ranked, because figures are missing: {', '.join(missing)}.</p>" if missing else ""
    )
    gap = (
        f"<p><b>{unrated:,} recent articles are not rated yet</b> and are not counted.</p>"
        if unrated
        else ""
    )
    return (
        TEMPLATE.replace("COMPANIES", str(len(ranked)))
        .replace("UNRATED", gap)
        .replace("PRICE_DAY", last_day)
        .replace("NEWS_LENGTH", str(DAYS_OF_NEWS))
        .replace("NEWS_DAY", until.strftime("%Y-%m-%d"))
        .replace("LEFT_OUT", left_out)
        .replace("ROWS", rows)  # Last, so that no headline is changed.
    )


TEMPLATE = """<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>SignalForge report</title>
<meta name="viewport" content="width=device-width">
<style>
:root{color-scheme:light dark;--bg:light-dark(#fff,#161616);--ink:light-dark(#1a1a1a,#f0f0f0);
--soft:light-dark(#606060,#b0b0b0);--line:light-dark(#e2e2e2,#383838);
--track:light-dark(#ececec,#333);--total:light-dark(#2a6fc9,#5fa0ee);
--news:light-dark(#6d6d6d,#a8a8a8);--good:light-dark(#17693a,#7fd6a0);
--bad:light-dark(#a32020,#ff9d94)}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.5 system-ui,"Segoe UI",sans-serif}
main{max-width:1100px;margin:auto;padding:28px 20px 60px}
h1{font-size:32px;line-height:1.15;margin:0 0 8px}p{max-width:75ch;margin:0 0 10px}
.soft,small,time{color:var(--soft)}
table{width:100%;border-collapse:collapse;margin-top:20px;font-variant-numeric:tabular-nums}
th{text-align:left;font-weight:400;color:var(--soft);font-size:14px;padding:6px 8px;
border-bottom:1px solid var(--line)}
td{padding:12px 8px 2px;vertical-align:top}
.more td{padding:0 8px 12px;border-bottom:1px solid var(--line)}
.place{color:var(--soft);width:40px}
.bar{display:inline-block;width:90px;height:9px;border-radius:3px;background:var(--track);
margin-right:8px;overflow:hidden}
.bar i{display:block;height:100%}.total i{background:var(--total)}.news i{background:var(--news)}
small{display:block;font-size:14px}
ul{list-style:none;margin:0;padding:0;font-size:15px}li{margin:2px 0;overflow-wrap:anywhere}
.good b{color:var(--good)}.bad b{color:var(--bad)}time{margin:0 6px;font-size:14px}
@media(max-width:760px){thead{display:none}table,tbody{display:block}
tr{display:flex;flex-wrap:wrap;gap:2px 14px;padding-top:12px}td{padding:0}
.more{padding:4px 0 12px;border-bottom:1px solid var(--line)}.more td{padding:0;border:0}
.more td:first-child{display:none}.place{width:auto}.company,.score,.newscell{flex-basis:80%}
.score::before{content:"Score ";color:var(--soft)}
.newscell::before{content:"News ";color:var(--soft)}
td[data-l]::before{content:attr(data-l) " ";color:var(--soft)}}
</style></head><body><main>
<h1>How the COMPANIES companies rank, with their news</h1>
<p>Scores run from 0 to 100 and compare these companies with each other, using prices up to
PRICE_DAY. News covers the NEWS_LENGTH days up to NEWS_DAY, rated by a language model:
50 is balanced, and higher is better. A story with nearly the same headline counts once.</p>
<p><b>The news does not change the score.</b> In our test, it did not predict the next 5 days'
returns. This is a student project and not investment advice.</p>
UNRATED
<table><thead><tr><th></th><th>Company</th><th>Score</th><th>Business</th><th>Trend</th>
<th>Value</th><th>Safety</th><th>News</th></tr></thead><tbody>ROWS</tbody></table>
LEFT_OUT
</main></body></html>"""


def main():
    parser = argparse.ArgumentParser(description="Write the ranking with news beside it.")
    parser.add_argument("--rank", type=Path, required=True, help="output of signalforge rank")
    parser.add_argument("--data", type=Path, default=Path("data/news"))
    parser.add_argument("--out", type=Path, default=Path("out/report.html"))
    options = parser.parse_args()
    ratings = alpaca.load(options.data / "ratings.jsonl")
    if not ratings:
        raise SystemExit("There are no ratings. Run news_reader.rate first.")
    ranked, last_day = read_ranking(options.rank)
    unknown = [row["ticker"] for row in ranked if row["ticker"] not in rating.NAMES]
    if unknown:
        raise SystemExit(f"No news about {', '.join(unknown[:5])}. Rank the real companies.")
    until = max(alpaca.moment(row["known_at"]) for row in ratings)
    news = recent_news(ratings, alpaca.load(options.data / "articles.jsonl"), until)
    options.out.parent.mkdir(parents=True, exist_ok=True)
    options.out.write_text(page(ranked, last_day, news, until), "utf-8")
    print(f"{len(ranked)} companies ranked on {last_day}, news up to {until:%Y-%m-%d}")
    print(f"Open {options.out.resolve()}")


if __name__ == "__main__":
    main()
