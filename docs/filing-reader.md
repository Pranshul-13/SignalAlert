# Filing reader

Companies announce results in a press release, days or weeks before the full quarterly report. A language model can read figures from the release on the same day. This part measures how often it reads them correctly.

**Status:** the test set builder, the scoring and a rule-based reader work on made-up filings. No language model has been measured yet.

## The test set

`filing_reader.build` downloads public filings of 30 large companies from the SEC.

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
| Correct | Within 0.1% of the reported figure, or to the cent for earnings per share. The sign and the unit count |
| Wrong | Any other answer |
| Missing | The figure is in the release, but there was no usable answer |
| Remembered | On an altered copy, the answer is the original figure |
| Proven | The answer's quote is really in the release and states the value |
| Not checkable | An answer for a figure that was not found in the release |

The 95% interval is Wilson's. It treats answers as independent, although figures from one release are not, so the true uncertainty of the `all` row is larger.

## Known limits

- Finding out whether a release states a figure is automatic. A number of 3 or more digits can match by chance, and unusual rounding can be missed.
- For revenue, any total that the company reports as revenue is accepted, for example before or after interest expense at a bank.
- Fourth-quarter earnings per share are not tested, because annual reports don't contain them.
- Fourth-quarter revenue and net income are the annual figure less the nine months reported before.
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
