# Filing reader

Companies announce results in a press release, days or weeks before the full quarterly report. A language model can read figures from the release on the same day. This part measures how often it reads them correctly.

**Status:** the test set, the scoring and a rule-based reader work on real filings. A language model, Amazon Nova 2 Lite, reads 94.4% of the figures correctly on held-out companies, where the rules reach 70.5%.

## Results so far

The test set has 270 real releases of 30 companies, filed from October 2024 to December 2026, with 1,473 figures to read.

| Reader | Development, 10 companies | Held out, 20 companies | 95% interval, held out |
| --- | ---: | ---: | --- |
| Fixed rules, no language model | 77.6% | **70.5%** | 68% to 73% |
| Amazon Nova 2 Lite, first prompt | 93.1% | not scored | |
| Amazon Nova 2 Lite, second prompt | 93.5% | not scored | |
| Amazon Nova 2 Lite, final prompt | 94.5% | **94.4%** | 93% to 96% |

On the altered copies of the development releases, Nova 2 Lite read 90.1% correctly with the first prompt, 91.2% with the second and 93.3% with the final one. It never reported an original figure, so it reads instead of remembering. Each run read 90 releases and their altered copies, and cost about $0.73.

The second prompt names the mistakes of the first run. Shareholders' equity rose from 85% to 94%, and net income fell from 99% to 95%. Operating cash flow stayed at 67%: when a table prints the quarter before the year to date, the model still takes the first column. The overall difference of two figures is too small to call an improvement.

With the final prompt, the model copies the cash flow of every period with its length, and the program takes the longest. That raised operating cash flow to 82%. The prompt was fixed on December 26, 2026, before any model read a held-out release, and the held-out companies were scored once.

On held-out companies, the model read 940 of 996 figures correctly, and 941 on the altered copies, again without reporting an original figure. By figure: revenue, diluted earnings per share, total assets and shareholders' equity 100%, cash 98%, net income 89%, operating cash flow 75%. It was better than the rules on 14 of 20 companies, equal on 2 and worse on 4. Its weakest companies are Goldman Sachs (68%) and Disney (85%).

The interval above treats every figure as independent, but the figures of one company go wrong together. Drawing the 20 companies again at random gives 92% to 97% for the model, and a lead over the rules of 11 to 40 points. A run over all 180 releases and their altered copies cost about $1.59, by the prices given to the program.

On the development companies, the largest known weakness is UnitedHealth's cash, where the model takes the total that includes short-term investments.

The rules were written by looking at the development companies only, and scored once on the others. By figure, on held-out companies: total assets 87%, diluted earnings per share 80%, cash 74%, shareholders' equity 68%, net income 66%, operating cash flow 66%, revenue 58%.

Typical mistakes show what a language model has to do better. Boeing prints nine months before the quarter. Others report net income with and without minority owners in rows that look alike. UnitedHealth files pictures of pages, with their words as hidden text and no tables.

## The test set

`filing_reader.build` downloads public filings of 30 large companies from the SEC, slowly, and waits if the SEC asks it to.

1. **Release:** the press release attached to a Form 8-K that announces results. If there are several before a report, the last one counts, because earlier ones are often previews.
2. **Right answers:** the figures in the machine-readable part of the quarterly or annual report that followed. Nobody has to label anything by hand.
3. **Figures:** revenue, net income, diluted earnings per share, operating cash flow since the fiscal year began, cash, total assets and shareholders' equity.
4. **Stated or not:** a figure only counts towards accuracy if the release contains it. Short releases often have no balance sheet.
5. **Held out:** two thirds of the companies form the `test` split. Prompts and rules are developed on the other third, `dev`. Whole companies are held out, because a company's releases look alike.

## Reading or remembering?

A language model may have seen these companies' results in training. It could then answer correctly without reading the release.

Each release therefore has an **altered copy**, in which every stated figure is changed by 3% to 9%. A model that reads reports the new figure. A model that remembers reports the old one, and is counted as `remembered`.

## The numbers

| Name | Meaning |
| --- | --- |
| Accuracy | Correct answers / all figures stated in the release |
| Correct | Equal to the reported figure when rounded as in the release. The sign and the unit count. A tolerance in percent would accept net income including minority owners, which can differ by 0.1% |
| Wrong | Any other answer |
| Missing | The figure is in the release, but there was no usable answer |
| Remembered | On an altered copy, the answer is the original figure |
| Proven | The answer's quote is really in the release and states the value |
| Not checkable | An answer for a figure that was not found in the release |

The 95% interval is Wilson's. It treats answers as independent, although figures from one release are not, so the true uncertainty of the `all` row is larger.

## Known limits

- Finding out whether a release states a figure is automatic. A check of the row names around all 1,473 figures found one match by chance: a loss of $0.18 per share at Honeywell, whose report was recast after the release. Figures with fewer than 3 digits are left out.
- For revenue, any total that the company reports as revenue is accepted, for example before or after interest expense at a bank.
- Fourth-quarter earnings per share are not tested, because annual reports don't contain them.
- Fourth-quarter revenue and net income are the annual figure less the nine months reported before. This can differ from the release by a unit or two of rounding, and then the release's figure counts.
- Altered copies keep last year's figures and growth rates, so the numbers no longer add up. A round figure such as "$95 billion" also stays.
- The companies are large and still listed. Smaller companies' releases may be harder to read.

## Which model

Models will run through **Amazon Bedrock**, which offers models of several companies behind one interface. Comparing their accuracy and cost on the same releases is the goal. Each provider sits behind a small interface, so Azure or a model on the user's own computer can be added.

The model copies each number as printed, with its unit, the months it covers and a quote. For operating cash flow it copies every period of the fiscal year, and the program takes the longest, which is the year to date. The program does the arithmetic, because models make mistakes with zeros. A figure that it can't use, such as one with an unknown unit, counts as missing, and the rest of the reply still counts. The prompt is in `filing_reader/prompt.py`.

Three things protect the budget:

- `--dry-run` shows the expected cost without asking a model.
- `--max-cost` stops a run before it costs more, 5 dollars unless changed. It counts requests that are still under way.
- Every reply is saved in `data/filings/replies`, so the same question is never paid for twice.

Keys stay on the user's computer. The program leaves them to Amazon's library, and never reads, prints or saves them itself.

## Run it

```bash
python3 -m filing_reader.build --contact you@example.com
python3 -m filing_reader.baseline --out out/baseline.jsonl
python3 -m filing_reader.score out/baseline.jsonl
```

The SEC asks automated tools for a contact address, which is sent only to the SEC. The releases belong to the companies, so they stay in `data/`, which git ignores. Add `--split test` to the last command only for a final result.

## Run a model on Windows

Everything runs in PowerShell, in the folder of this repository. It needs Python 3.9 or later and an AWS account with access to Bedrock.

**1. Install Amazon's library.**

```powershell
python -m pip install --upgrade boto3
```

**2. Build the test set.** This takes several minutes. Use your own email address.

```powershell
python -m filing_reader.build --contact you@example.com
```

**3. Make a key.** In the AWS console, switch to the region N. Virginia (us-east-1) and open Amazon Bedrock, then **API keys**, then **Short-term API keys**, then **Generate**. It works for at most 12 hours.

**4. Give the key to this window only.** The command asks for it, so it does not end up in the command history. Closing the window forgets it.

```powershell
$key = Read-Host "Bedrock key" -AsSecureString
$env:AWS_BEARER_TOKEN_BEDROCK = [Net.NetworkCredential]::new("", $key).Password
```

**5. Try 2 releases.** Copy the model's ID from the Bedrock model catalog, and its two prices from the Bedrock price list. The prices here are only examples.

```powershell
python -m filing_reader.read --model MODEL_ID --input-price 0.25 --output-price 1.25 --limit 2 --max-cost 0.50 --out out/try.jsonl
```

If the model doesn't support JSON schemas, such as Amazon Nova 2 Lite, add `--no-schema`. Accounts made with the new AWS sign-up have one fixed region. If it is Ohio, make the key there and add `--region us-east-2`.

**6. Read all development companies, and score the answers.**

```powershell
python -m filing_reader.read --model MODEL_ID --input-price 0.25 --output-price 1.25 --max-cost 3 --out out/model-dev.jsonl
python -m filing_reader.score out/model-dev.jsonl
```

Only when the prompt and the models are final, do the same once with `--split test`.
