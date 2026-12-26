# Filing reader

Companies announce results in a press release, days or weeks before the full quarterly report. A language model can read figures from the release on the same day. This part measures how often it reads them correctly.

**Status:** the test set, the scoring and a rule-based reader work on real filings. No language model has been measured yet.

## Results so far

The test set has 270 real releases of 30 companies, filed from October 2024 to December 2026, with 1,473 figures to read.

| Reader | Development, 10 companies | Held out, 20 companies | 95% interval, held out |
| --- | ---: | ---: | --- |
| Fixed rules, no language model | 77.6% | **70.5%** | 68% to 73% |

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

Keys stay on the user's computer and are never part of this repository. Answers are saved, so scoring again costs nothing.

## Run it

```bash
python3 -m filing_reader.build --contact you@example.com
python3 -m filing_reader.baseline --out out/baseline.jsonl
python3 -m filing_reader.score out/baseline.jsonl
```

The SEC asks automated tools for a contact address, which is sent only to the SEC. The releases belong to the companies, so they stay in `data/`, which git ignores. Add `--split test` to the last command only for a final result.
