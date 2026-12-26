"""Finds figures in the text of a release, and changes them."""

import math
import re

SCALES = (1, 1_000, 1_000_000)  # Tables are in dollars, thousands or millions.
WORDS = {"million": 1e6, "billion": 1e9, "trillion": 1e12}
NUMBER = r"\d{1,3}(?:,\d{3})+(?:\.\d+)?|\d+(?:\.\d+)?|\.\d+"
TOKEN = re.compile(rf"(?<![\w.,])({NUMBER})(?![\d,]*\d|\w)(\s+(?:million|billion|trillion)\b)?", re.I)
MIN_DIGITS = 3  # A shorter number would be found by chance too often.


def digits(token):
    return len(re.sub(r"\D", "", token).lstrip("0"))


def decimals(token):
    return len(token.partition(".")[2])


def plain(token):
    return float(token.replace(",", ""))


def shows(token, word, value, per_share):
    """The scale at which a number in the text states a value, or None.

    The number must be the value rounded to the number's own last digit. Signs are ignored, because
    losses are written in many ways.
    """
    if per_share:
        return 1 if not word and decimals(token) == 2 and plain(token) == round(abs(value), 2) else None
    if digits(token) < MIN_DIGITS:
        return None
    scales = (WORDS[word.strip().lower()],) if word else SCALES
    for scale in scales:
        if abs(abs(value) / scale - plain(token)) <= 0.5 * 10 ** -decimals(token) + 1e-9:
            return scale
    return None


def exact_scales(text, value, per_share):
    """Every (scale, decimals) at which the text states the value in full, not in round billions."""
    found = set()
    for match in TOKEN.finditer(text):
        token, word = match.groups()
        scale = shows(token, word, value, per_share)
        if scale and not word:
            found.add((scale, decimals(token)))
    return found


def nearest(text, value, units):
    """The figure in the text that is closest to a value and within some units of its last digit."""
    best = None
    for match in TOKEN.finditer(text):
        token, word = match.groups()
        if word or digits(token) <= MIN_DIGITS:
            continue
        for scale in SCALES:
            gap = abs(abs(value) / scale - plain(token))
            if gap <= units * 10 ** -decimals(token) and (best is None or gap * scale < best[0]):
                best = gap * scale, plain(token) * scale
    return None if best is None else math.copysign(best[1], value)


def is_stated(text, value, per_share=False):
    return bool(exact_scales(text, value, per_share))


def replace(text, changes):
    """Replaces every statement of old values. `changes` holds (old, new, per_share)."""

    def change(match):
        token, word = match.groups()
        for old, new, per_share in changes:
            scale = shows(token, word, old, per_share)
            if scale:
                places = decimals(token)
                comma = "," if "," in token or abs(new) / scale >= 1000 else ""
                return f"{abs(new) / scale:{comma}.{places}f}{word or ''}"
        return match.group(0)

    return TOKEN.sub(change, text)
