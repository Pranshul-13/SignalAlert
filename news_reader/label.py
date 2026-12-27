"""Lets a person rate a sample of the articles, to measure a model against.

Usage: python3 -m news_reader.label [--again] [--terminal]

It opens a page in the browser, served by this program to this computer only. It never shows what a
model said, because that would influence the person. Every answer is saved at once in
data/news/labels.jsonl, so it can be continued later.
"""

import argparse
import hashlib
import http.server
import json
import secrets
import sys
import webbrowser
from pathlib import Path

from news_reader import alpaca, rating

SAMPLE_SIZE = 120
AGAIN_SIZE = 40
ANSWERS = {"n": ("neutral", 1)} | {
    letter + str(importance): (effect, importance)
    for letter, effect in (("g", "good"), ("b", "bad"))
    for importance in (1, 2, 3)
}
HELP = "g1 g2 g3 = good, b1 b2 b3 = bad, n = neutral, u = undo, ? = definitions, q = stop"


def sample(articles, size=SAMPLE_SIZE):
    """The same articles every time, chosen by a hash of their id, so nobody picks them."""
    questions = [(article, company) for article in articles for company in article["companies"]]

    def key(question):
        return hashlib.sha256(f"label {question[0]['id']} {question[1]}".encode()).hexdigest()

    return sorted(questions, key=key)[:size]


def again(questions):
    """Some of the questions in another order. A person's agreement with their own earlier answers
    shows how much agreement a model can reach at best."""

    def key(question):
        return hashlib.sha256(f"again {question[0]['id']} {question[1]}".encode()).hexdigest()

    return sorted(questions, key=key)[:AGAIN_SIZE]


class Session:
    """The questions, and the answers so far. Every answer is saved at once."""

    def __init__(self, questions, path):
        self.questions = questions
        self.path = path
        self.rows = alpaca.load(path)

    def left(self):
        answered = {(row["id"], row["company"]) for row in self.rows}
        return [q for q in self.questions if (q[0]["id"], q[1]) not in answered]

    def give(self, answer, article_id=None):
        """Answers the next question, or undoes with "u". Returns whether that was possible.

        An answer for another article than the next is refused, such as a second click on a slow
        page.
        """
        answer = answer.strip().lower()
        left = self.left()
        if answer == "u" and self.rows:
            self.rows.pop()
        elif answer in ANSWERS and left and article_id in (None, left[0][0]["id"]):
            effect, importance = ANSWERS[answer]
            article, company = left[0]
            found = {"effect": effect, "importance": importance}
            self.rows.append({"id": article["id"], "company": company} | found)
        else:
            return False
        alpaca.save(self.path, self.rows)
        return True

    def state(self):
        """What the page shows."""
        left = self.left()
        state = {"done": len(self.questions) - len(left), "total": len(self.questions)}
        if left:
            article, company = left[0]
            state |= {"id": article["id"], "company": rating.NAMES[company], "ticker": company}
            state["parts"] = [
                article[part].strip() for part in ("headline", "summary", "content")
            ]
        return state


def in_terminal(session, ask=input, show=print):
    """Asks in the terminal. Returns whether all are answered."""
    show(rating.DEFINITIONS)
    while left := session.left():
        article, company = left[0]
        number = len(session.questions) - len(left) + 1
        show(f"\n{'=' * 80}\n{number} of {len(session.questions)}")
        show(f"{rating.NAMES[company]} ({company})\n\n{rating.text(article)}\n\n{HELP}")
        while True:
            answer = ask("> ").strip().lower()
            if answer == "q":
                return False
            if session.give(answer):
                break
            show(rating.DEFINITIONS if answer == "?" else HELP)
    return True


def server(session, port=0):
    """A web server for this computer only. The address it returns holds a secret, so that other
    pages in the same browser can neither read the articles nor answer."""
    secret = secrets.token_urlsafe(16)

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def send(self, content, kind):
            self.send_response(200)
            self.send_header("Content-Type", f"{kind}; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(content.encode())

        def do_GET(self):
            if self.path == f"/{secret}/":
                definitions = json.dumps(rating.DEFINITIONS).replace("<", "\\u003c")
                self.send(PAGE.replace("DEFINITIONS", definitions), "text/html")
            elif self.path == f"/{secret}/state":
                self.send(json.dumps(session.state()), "application/json")
            else:
                self.send_error(404)

        def do_POST(self):
            if self.path != f"/{secret}/answer":
                self.send_error(404)
                return
            size = min(int(self.headers.get("Content-Length") or 0), 1000)
            try:
                given = json.loads(self.rfile.read(size))
                session.give(str(given["answer"]), str(given["id"]))
            except (ValueError, KeyError, TypeError):
                self.send_error(400)
                return
            self.send(json.dumps(session.state()), "application/json")

    # One request at a time, so that answers can't overtake each other.
    made = http.server.HTTPServer(("127.0.0.1", port), Handler)
    return made, f"http://127.0.0.1:{made.server_port}/{secret}/"


PAGE = """<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><title>Rate the news</title>
<meta name="viewport" content="width=device-width">
<style>
:root{color-scheme:light dark;--bg:light-dark(#f7f7f5,#161616);--card:light-dark(#fff,#212121);
--ink:light-dark(#1b1b1b,#f1f1f1);--soft:light-dark(#5c5c5c,#b5b5b5);--line:light-dark(#d9d9d6,#404040);
--good:light-dark(#17693a,#7fd6a0);--bad:light-dark(#a32020,#ff9d94)}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:20px/1.6 system-ui,"Segoe UI",sans-serif}
main{max-width:820px;margin:auto;padding:24px 20px 60px}
.top{display:flex;justify-content:space-between;color:var(--soft);font-size:17px}
progress{width:100%;height:8px;accent-color:var(--good)}
.card{background:var(--card);border:1px solid var(--line);border-radius:12px;padding:24px 28px;margin:16px 0}
.company{color:var(--soft);font-size:18px;margin:0}
h1{font-size:28px;line-height:1.3;margin:4px 0 14px}
.card p{margin:0 0 14px;white-space:pre-line;overflow-wrap:anywhere}
.row{display:grid;grid-template-columns:90px repeat(3,1fr);gap:10px;align-items:center;margin:10px 0}
.row b{font-size:19px}
button{font:inherit;font-size:18px;min-height:52px;border:2px solid var(--line);border-radius:10px;
background:var(--card);color:var(--ink);cursor:pointer}
button:hover{border-color:currentColor}button:focus-visible{outline:3px solid var(--ink);outline-offset:2px}
.good{color:var(--good)}.bad{color:var(--bad)}.wide{grid-column:2/-1}
kbd{font:14px ui-monospace,Consolas,monospace;color:var(--soft);margin-left:6px}
#undo{border:0;background:none;color:var(--soft);text-decoration:underline;min-height:44px}
details{margin-top:18px;color:var(--soft);font-size:17px}details p{white-space:pre-line}
@media(max-width:560px){.row{grid-template-columns:repeat(3,1fr)}.row b,.wide{grid-column:1/-1}}
</style></head><body><main>
<div class="top"><span id="count"></span><button id="undo">Undo last</button></div>
<progress id="bar" value="0"></progress>
<section id="ask"><article class="card"><p class="company" id="company"></p><h1 id="headline"></h1>
<p id="summary"></p><p id="content"></p></article>
<div class="row"><b class="good">Good</b><button class="good" data-a="g1">Small<kbd>g1</kbd></button>
<button class="good" data-a="g2">Notable<kbd>g2</kbd></button>
<button class="good" data-a="g3">Major<kbd>g3</kbd></button></div>
<div class="row"><b class="bad">Bad</b><button class="bad" data-a="b1">Small<kbd>b1</kbd></button>
<button class="bad" data-a="b2">Notable<kbd>b2</kbd></button>
<button class="bad" data-a="b3">Major<kbd>b3</kbd></button></div>
<div class="row"><b>Neutral</b>
<button class="wide" data-a="n">Neutral, or not really about this company<kbd>n</kbd></button></div></section>
<section id="end" class="card" hidden><h1>All done, thank you.</h1><p>You can close this page.</p></section>
<p id="problem" class="bad" role="alert"></p>
<details open><summary>What the ratings mean</summary><p id="meaning"></p></details>
</main><script>
const $ = (id) => document.getElementById(id);
$('meaning').textContent = DEFINITIONS;
let current = '', busy = false, first = '';
function show(s) {
  $('count').textContent = s.done < s.total ? `Article ${s.done + 1} of ${s.total}` : `${s.total} of ${s.total}`;
  $('bar').max = s.total; $('bar').value = s.done; $('undo').disabled = !s.done;
  $('ask').hidden = s.done === s.total; $('end').hidden = s.done < s.total;
  current = s.id || '';
  if (!s.id) return;
  $('company').textContent = `${s.company} (${s.ticker})`;
  ['headline', 'summary', 'content'].forEach((k, i) => { $(k).textContent = s.parts[i]; $(k).hidden = !s.parts[i]; });
  scrollTo(0, 0);
}
async function talk(path, options) {
  if (busy) return;
  busy = true;
  try {
    const r = await fetch(path, options);
    if (!r.ok) throw new Error();
    show(await r.json()); $('problem').textContent = '';
  } catch { $('problem').textContent = 'Not saved. Is the program still running in the terminal? Start it again and use the page it opens.'; }
  busy = false;
}
const give = (answer) => talk('answer', {method: 'POST', body: JSON.stringify({answer, id: current})});
document.querySelectorAll('[data-a]').forEach((b) => b.addEventListener('click', () => { b.blur(); give(b.dataset.a); }));
$('undo').addEventListener('click', () => give('u'));
addEventListener('keydown', (e) => {
  if (e.ctrlKey || e.metaKey || e.altKey || e.repeat) return;
  const k = e.key.toLowerCase();
  if (k === 'g' || k === 'b') first = k;
  else if (first && '123'.includes(k)) { give(first + k); first = ''; }
  else { first = ''; if (k === 'n' && current) give('n'); }
});
talk('state');
</script></body></html>"""


def main():
    parser = argparse.ArgumentParser(description="Rate a sample of the news yourself.")
    parser.add_argument("--data", type=Path, default=Path("data/news"))
    parser.add_argument("--again", action="store_true", help="repeat 40, to see if you agree")
    parser.add_argument("--terminal", action="store_true", help="ask here, not in the browser")
    options = parser.parse_args()
    questions = sample(alpaca.load(options.data / "articles.jsonl"))
    file = "labels.jsonl"
    if options.again:
        questions, file = again(questions), "labels_again.jsonl"
    if not questions:
        raise SystemExit("There are no articles. Run news_reader.alpaca first.")
    session = Session(questions, options.data / file)
    try:
        if options.terminal:
            # The Windows console may not have every character of an article.
            sys.stdout.reconfigure(errors="replace")
            in_terminal(session)
        else:
            running, address = server(session)
            print(f"Rate the news in your browser. If no page opens, go to:\n{address}")
            print("Keep this window open meanwhile. Press Ctrl+C here to stop.", flush=True)
            webbrowser.open(address)
            running.serve_forever()
    except (EOFError, KeyboardInterrupt):
        pass
    done = len(questions) - len(session.left())
    print(f"\nSaved {done} of {len(questions)}. The same command continues.")


if __name__ == "__main__":
    main()
